/*
 * Copyright (c) 2026 Germán Méndez Bravo (Kronuz)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

// Text to index terms with Xapian TermGenerator's word rules, case folding, stemming
// strategies, stop strategies, and CJK n-grams, appended in bulk to a caller's term_buffer.
// The rules are in docs/RULES.md.

#pragma once

#include "snowball.hh"
#include "unicode.hh"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace analysis {

enum class stem_strategy : std::uint8_t {
	none,   // unstemmed terms only
	some,   // unstemmed terms, plus positionless Z-prefixed stems of words starting with a letter
	all,    // stemmed terms only
	all_z,  // Z-prefixed stemmed terms only
};

enum class stop_strategy : std::uint8_t {
	none,     // index stop words
	all,      // drop stop words entirely
	stemmed,  // drop only the Z-prefixed stems of stop words (stem_strategy::some)
};

// A set of stop words, matched against lowercased words.
class stopper {
public:
	stopper() = default;
	stopper(std::initializer_list<std::string_view> words) {
		for (auto w : words) { add(w); }
	}
	void add(std::string_view word) { words_.emplace(word); }
	bool operator()(std::string_view word) const { return words_.find(word) != words_.end(); }

private:
	struct hash {
		using is_transparent = void;
		std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
	};
	std::unordered_set<std::string, hash, std::equal_to<>> words_;
};

// Letters, marks, numbers, and connector punctuation.
constexpr bool is_word_char(char32_t c) noexcept {
	using k = unicode::category;
	auto cat = unicode::category_of(c);
	return (cat >= k::uppercase_letter && cat <= k::other_number) || cat == k::connector_punctuation;
}

// Word characters split into n-grams under cjk_ngram: the Unicode 17.0 blocks of Chinese,
// Japanese, Korean, Thai, Lao, Myanmar, and Khmer, and the halfwidth forms.
constexpr bool is_ngram_char(char32_t c) noexcept {
	constexpr char32_t ranges[][2] = {
		{0x0E00, 0x0E7F},    // Thai
		{0x0E80, 0x0EFF},    // Lao
		{0x1000, 0x109F},    // Myanmar
		{0x1100, 0x11FF},    // Hangul Jamo
		{0x1780, 0x17FF},    // Khmer
		{0x3000, 0x303F},    // CJK Symbols and Punctuation
		{0x3040, 0x309F},    // Hiragana
		{0x30A0, 0x30FF},    // Katakana
		{0x3100, 0x312F},    // Bopomofo
		{0x3130, 0x318F},    // Hangul Compatibility Jamo
		{0x3190, 0x319F},    // Kanbun
		{0x31A0, 0x31BF},    // Bopomofo Extended
		{0x31F0, 0x31FF},    // Katakana Phonetic Extensions
		{0x3200, 0x32FF},    // Enclosed CJK Letters and Months
		{0x3400, 0x4DBF},    // CJK Unified Ideographs Extension A
		{0x4E00, 0x9FFF},    // CJK Unified Ideographs
		{0xA700, 0xA71F},    // Modifier Tone Letters
		{0xA960, 0xA97F},    // Hangul Jamo Extended-A
		{0xA9E0, 0xA9FF},    // Myanmar Extended-B
		{0xAA60, 0xAA7F},    // Myanmar Extended-A
		{0xAC00, 0xD7AF},    // Hangul Syllables
		{0xD7B0, 0xD7FF},    // Hangul Jamo Extended-B
		{0xF900, 0xFAFF},    // CJK Compatibility Ideographs
		{0xFE30, 0xFE4F},    // CJK Compatibility Forms
		{0xFF61, 0xFFDC},    // Halfwidth CJK punctuation, katakana, and hangul
		{0x1AFF0, 0x1AFFF},  // Kana Extended-B
		{0x1B000, 0x1B0FF},  // Kana Supplement
		{0x1B100, 0x1B12F},  // Kana Extended-A
		{0x1B130, 0x1B16F},  // Small Kana Extension
		{0x20000, 0x2A6DF},  // CJK Unified Ideographs Extension B
		{0x2A700, 0x2B73F},  // CJK Unified Ideographs Extension C
		{0x2B740, 0x2B81F},  // CJK Unified Ideographs Extension D
		{0x2B820, 0x2CEAF},  // CJK Unified Ideographs Extension E
		{0x2CEB0, 0x2EBEF},  // CJK Unified Ideographs Extension F
		{0x2EBF0, 0x2EE5F},  // CJK Unified Ideographs Extension I
		{0x2F800, 0x2FA1F},  // CJK Compatibility Ideographs Supplement
		{0x30000, 0x3134F},  // CJK Unified Ideographs Extension G
		{0x31350, 0x323AF},  // CJK Unified Ideographs Extension H
	};
	if (c < 0x0E00) { return false; }
	for (const auto& r : ranges) {
		if (c < r[0]) { return false; }
		if (c <= r[1]) { return true; }
	}
	return false;
}

namespace detail {

constexpr bool is_digit(char32_t c) noexcept { return unicode::category_of(c) == unicode::category::decimal_number; }

// Removed wherever they appear: zero-width non-joiner and joiner, word joiner, and
// zero-width no-break space.
constexpr bool is_ignorable(char32_t c) noexcept { return c == 0x200C || c == 0x200D || c == 0x2060 || c == 0xFEFF; }

// A character between two word characters that joins them: a letter infix joins unless
// both are digits, a numeric infix only when both are. append is what the word keeps
// (0 drops the character).
struct infix {
	enum kind_t : std::uint8_t { none, letter, numeric } kind = none;
	char32_t append = 0;
};

constexpr infix infix_of(char32_t c) noexcept {
	switch (c) {
		case U'&':
		case U'\'':
		case 0x00B7:  // middle dot
		case 0x05F4:  // Hebrew punctuation gershayim
		case 0x2027:  // hyphenation point
			return {infix::letter, c};
		case 0x2019:  // right single quotation mark
		case 0x201B:  // single high-reversed-9 quotation mark
			return {infix::letter, U'\''};
		case 0x00AD:  // soft hyphen
			return {infix::letter, 0};
		case U',':
		case U'.':
		case U';':
		case 0x037E:  // Greek question mark
		case 0x0589:  // Armenian full stop
		case 0x060D:  // Arabic date separator
		case 0x07F8:  // NKo comma
		case 0x2044:  // fraction slash
		case 0xFE10:  // presentation form for vertical comma
		case 0xFE13:  // presentation form for vertical colon
		case 0xFE14:  // presentation form for vertical semicolon
			return {infix::numeric, c};
		case 0x200B:  // zero width space
			return {infix::numeric, 0};
		default:
			return {};
	}
}

constexpr bool is_acronym_letter(char c) noexcept { return c >= 'A' && c <= 'Z'; }

// Per byte: its lowercase when it is an ASCII word character; 1 when it may join or extend a
// word (a byte of a multi-byte character, an infix, '+' or '#'); 0 when it ends one.
inline constexpr auto ascii_word = [] {
	std::array<unsigned char, 256> t{};
	for (char32_t c = 0; c < 256; ++c) {
		if (c >= 0x80 || infix_of(c).kind != infix::none || c == U'+' || c == U'#') {
			t[c] = 1;
		} else if (is_word_char(c)) {
			t[c] = static_cast<unsigned char>(unicode::tolower(c));
		}
	}
	return t;
}();

constexpr bool is_ascii_word(char b) noexcept { return ascii_word[static_cast<unsigned char>(b)] > 1; }

}  // namespace detail

// The terms of index_text calls, appended in order: their bytes back to back, and per
// occurrence the end of its bytes, its position and whether it is a Z stem. The caller owns it
// and reuses it: clear() keeps the memory, so once the buffer has held as many terms, adding a
// document's terms allocates nothing.
class term_buffer {
public:
	struct term {
		std::string_view text;
		std::uint32_t position;  // 0: none
		bool z;                  // a stem for the field's Z twin (stem_strategy some and all_z)
	};

	class iterator {
	public:
		using value_type = term;
		using difference_type = std::ptrdiff_t;
		iterator() = default;
		term operator*() const noexcept { return (*b_)[i_]; }
		iterator& operator++() noexcept {
			++i_;
			return *this;
		}
		iterator operator++(int) noexcept {
			auto it = *this;
			++i_;
			return it;
		}
		bool operator==(const iterator&) const noexcept = default;

	private:
		friend class term_buffer;
		iterator(const term_buffer* b, std::size_t i) noexcept : b_(b), i_(i) {}
		const term_buffer* b_ = nullptr;
		std::size_t i_ = 0;
	};

	std::size_t size() const noexcept { return entries_.size(); }
	bool empty() const noexcept { return entries_.empty(); }
	term operator[](std::size_t i) const noexcept {
		const std::size_t from = i ? entries_[i - 1].end : 0;
		const entry& e = entries_[i];
		return {std::string_view(bytes_.data() + from, e.end - from), e.position, e.z};
	}
	iterator begin() const noexcept { return {this, 0}; }
	iterator end() const noexcept { return {this, entries_.size()}; }

	// Forgets the terms and keeps the memory.
	void clear() noexcept {
		used_ = 0;
		entries_.clear();
	}

private:
	friend class term_generator;

	struct entry {
		std::size_t end;  // a term's bytes run from the previous entry's end to its own
		std::uint32_t position;
		bool z;
	};

	// Room for n more bytes after the terms' bytes, not yet theirs: returns where it starts.
	char* room(std::size_t n) {
		if (bytes_.size() - used_ < n) { bytes_.resize(std::max(2 * bytes_.size(), used_ + n)); }
		return bytes_.data() + used_;
	}
	// n more bytes for the terms: returns where they go.
	char* extend(std::size_t n) {
		char* d = room(n);
		used_ += n;
		return d;
	}
	void append(std::string_view s) {
		if (!s.empty()) { std::memcpy(extend(s.size()), s.data(), s.size()); }
	}
	std::string_view since(std::size_t start) const noexcept { return {bytes_.data() + start, used_ - start}; }
	void add(std::uint32_t position, bool z) { entries_.push_back({used_, position, z}); }

	std::vector<char> bytes_;  // [0, used_) holds the terms' bytes; the rest is room
	std::size_t used_ = 0;
	std::vector<entry> entries_;
	std::string word_;  // a word off the ASCII path, as word_scanner collects it
};

// The word rules of the term generator, usable on their own: appends the word or acronym at a
// position to a caller's string, lowercased.
class word_scanner {
public:
	bool cjk_ngram = false;

	// Appends the word at p, which must start with a word character, to out and returns where it
	// ends. An acronym ("U.S.A.") is taken whole when one starts at p.
	const char* scan(const char* p, const char* end, std::string& out) {
		if (const char* after = acronym(p, end, out)) { return after; }
		return word(p, end, out);
	}

	// Whether the word at p is exactly the run of ASCII word characters [p, r): nothing joins,
	// extends or makes it an acronym. True when the text ends at r or an ASCII byte that ends a
	// word follows; false sends the word to the full rule.
	static bool ascii_word_ends(const char* p, const char* r, const char* end) noexcept {
		if (r == end) { return true; }
		const char b = *r;
		if (detail::ascii_word[static_cast<unsigned char>(b)] == 0) { return true; }
		// A numeric infix joins two digits only; a period after a capital may make an acronym.
		return detail::infix_of(static_cast<unsigned char>(b)).kind == detail::infix::numeric && !detail::is_digit(static_cast<unsigned char>(r[-1])) &&
		       !(b == '.' && r - p == 1 && detail::is_acronym_letter(*p));
	}

	// Appends the word at p to out and returns where it ends. A run of ASCII word characters is
	// appended at once and lowercased in place; every other character is decoded on its own.
	const char* word(const char* p, const char* end, std::string& out) const {
		const char* q = p;
		char32_t c = unicode::next_utf8(q, end);  // a word character, at [p, q)
		for (;;) {
			if (c < 0x80) {
				const char* r = q;
				while (r < end && detail::is_ascii_word(*r)) { ++r; }
				const std::size_t at = out.size();
				out.append(p, std::size_t(r - p));
				for (char *d = out.data() + at, *e = out.data() + out.size(); d < e; ++d) {
					*d = char(detail::ascii_word[static_cast<unsigned char>(*d)]);
				}
				c = static_cast<unsigned char>(r[-1]);
				p = r;
			} else {
				unicode::append_utf8(out, unicode::tolower(c));
				p = q;
			}
			const char32_t prev = c;
			// Skip ignorables, then continue with a word character or a valid infix.
			for (;;) {
				if (p == end) { return p; }
				q = p;
				c = unicode::next_utf8(q, end);
				if (!detail::is_ignorable(c)) { break; }
				p = q;
			}
			if (is_word_char(c)) {
				if (cjk_ngram && is_ngram_char(c)) { return p; }
				continue;
			}
			if (const auto in = detail::infix_of(c); in.kind != detail::infix::none) {
				const char* r = q;
				const char32_t next = r < end ? unicode::next_utf8(r, end) : 0;
				if (r > q && is_word_char(next) && !(cjk_ngram && is_ngram_char(next))) {
					const bool both_digits = detail::is_digit(prev) && detail::is_digit(next);
					if (in.kind == detail::infix::letter ? !both_digits : both_digits) {
						if (in.append) { unicode::append_utf8(out, in.append); }
						c = next;
						p = q;
						q = r;
						continue;
					}
				}
			}
			return suffix(p, end, out);
		}
	}

	// Appends a suffix of one to three '+' or '#' at p when no word character follows it.
	static const char* suffix(const char* p, const char* end, std::string& out) {
		const char* q = p;
		while (q < end && q - p < 4 && (*q == '+' || *q == '#')) { ++q; }
		if (q == p || q - p > 3) { return p; }
		if (q < end) {
			const char* r = q;
			if (is_word_char(unicode::next_utf8(r, end))) { return p; }
		}
		out.append(p, q);
		return q;
	}

	// Forgets the failed acronym chain a scan remembers. Call it when the text scanned
	// changes under the same pointers; scanning a new buffer needs no reset.
	void reset() noexcept { fail_from_ = fail_to_ = fail_end_ = nullptr; }

	// An acronym: single ASCII capitals separated by periods ("U.S.A.", "A.B"), not
	// followed by a word character. Appends it to out and returns where it ends; appends
	// nothing and returns nullptr when there is none.
	const char* acronym(const char* p, const char* end, std::string& out) {
		if (end - p < 3 || !detail::is_acronym_letter(p[0]) || p[1] != '.' || !detail::is_acronym_letter(p[2])) { return nullptr; }
		// Every start on a chain that failed fails the same way: scan the chain once.
		if (end == fail_end_ && p >= fail_from_ && p < fail_to_ && (p - fail_from_) % 2 == 0) { return nullptr; }
		const char* q = p + 1;
		while (end - q >= 2 && q[0] == '.' && detail::is_acronym_letter(q[1])) { q += 2; }
		const char* const chain_end = q;
		if (q < end && *q == '.') { ++q; }
		if (q < end) {
			const char* r = q;
			if (is_word_char(unicode::next_utf8(r, end))) {
				fail_from_ = p;
				fail_to_ = chain_end;
				fail_end_ = end;
				return nullptr;
			}
		}
		for (const char* l = p; l < chain_end; l += 2) { out.push_back(char(*l - 'A' + 'a')); }
		return q;
	}

private:
	const char* fail_from_ = nullptr;  // the last failed acronym chain [from, to) in a text ending at end
	const char* fail_to_ = nullptr;
	const char* fail_end_ = nullptr;
};

class term_generator {
public:
	stem_strategy stem = stem_strategy::some;
	stop_strategy stop = stop_strategy::stemmed;
	bool cjk_ngram = false;
	bool positions = true;             // false: no term takes a position
	std::size_t max_word_length = 64;  // in bytes, after lowercasing; longer words are dropped
	snowball::stemmer* stemmer = nullptr;
	const analysis::stopper* stop_words = nullptr;

	std::uint32_t termpos() const noexcept { return termpos_; }
	void set_termpos(std::uint32_t pos) noexcept { termpos_ = pos; }
	void increase_termpos(std::uint32_t delta = 100) noexcept { termpos_ += delta; }

	// Appends the terms of text to out, one per occurrence, in order; out keeps what it held.
	// Positions continue from termpos().
	void index_text(std::string_view text, term_buffer& out) {
		if ((stem == stem_strategy::all || stem == stem_strategy::all_z) && !stemmer) { return; }
		scanner_.cjk_ngram = cjk_ngram;
		scanner_.reset();
		const char* p = text.data();
		const char* const end = p + text.size();
		while (p < end) {
			if (static_cast<unsigned char>(*p) < 0x80) {
				if (!detail::is_ascii_word(*p)) {
					++p;
					continue;
				}
				// ASCII word bytes, lowercased into the buffer's room as they are classified; kept
				// when nothing joins the word, else the full rule rewrites them.
				char* const d0 = out.room(std::size_t(end - p));
				char* d = d0;
				const char* r = p;
				for (unsigned char l = detail::ascii_word[static_cast<unsigned char>(*r)];;) {
					*d++ = char(l);
					if (++r == end) { break; }
					l = detail::ascii_word[static_cast<unsigned char>(*r)];
					if (l <= 1) { break; }
				}
				if (word_scanner::ascii_word_ends(p, r, end)) {
					const std::size_t start = out.used_;
					out.used_ += std::size_t(d - d0);
					p = r;
					emit(out, start, true);
					continue;
				}
			} else {
				const char* q = p;
				const char32_t c = unicode::next_utf8(q, end);
				if (!is_word_char(c)) {
					p = q;
					continue;
				}
				if (cjk_ngram && is_ngram_char(c)) {
					p = ngrams(p, end, out);
					continue;
				}
			}
			out.word_.clear();
			p = scanner_.scan(p, end, out.word_);
			const std::size_t start = out.used_;
			out.append(out.word_);
			emit(out, start, true);
		}
	}

private:
	// Appends a run of n-gram characters as positional unigrams and positionless bigrams.
	const char* ngrams(const char* p, const char* end, term_buffer& out) {
		char prev[4], cur[4];
		std::size_t prev_n = 0;
		while (p < end) {
			const char* q = p;
			const char32_t c = unicode::next_utf8(q, end);
			if (!is_word_char(c) || !is_ngram_char(c)) { break; }
			out.word_.clear();
			unicode::append_utf8(out.word_, unicode::tolower(c));
			const std::size_t n = out.word_.size();
			std::memcpy(cur, out.word_.data(), n);
			std::size_t start = out.used_;
			out.append(out.word_);
			emit(out, start, true);
			if (prev_n) {
				start = out.used_;
				char* d = out.extend(prev_n + n);
				std::memcpy(d, prev, prev_n);
				std::memcpy(d + prev_n, cur, n);
				emit(out, start, false);
			}
			std::memcpy(prev, cur, n);
			prev_n = n;
			p = q;
		}
		return p;
	}

	// Makes the word appended to out since start into its terms, or drops it.
	void emit(term_buffer& out, std::size_t start, bool positional) {
		const std::string_view word = out.since(start);
		if (word.size() > max_word_length) {
			out.used_ = start;
			return;
		}
		const bool stopped = stop != stop_strategy::none && stop_words && (*stop_words)(word);
		if (stopped && stop == stop_strategy::all) {
			out.used_ = start;
			return;
		}
		const std::uint32_t pos = positional && positions ? ++termpos_ : 0;
		if (stem == stem_strategy::none || (stem == stem_strategy::some && (!stemmer || stopped))) {
			out.add(pos, false);
			return;
		}
		stems(out, start, pos);
	}

	// The terms of a word the stemmer sees: under some the word and, when it starts with a
	// letter, its positionless Z stem; under all and all_z the stem alone.
	void stems(term_buffer& out, std::size_t start, std::uint32_t pos) {
		const std::string_view word = out.since(start);
		if (stem == stem_strategy::some) {
			out.add(pos, false);
			const char* q = word.data();
			if (unicode::is_letter(unicode::next_utf8(q, word.data() + word.size()))) {
				out.append((*stemmer)(word));
				out.add(0, true);
			}
			return;
		}
		const std::string_view s = (*stemmer)(word);
		out.used_ = start;
		out.append(s);
		out.add(pos, stem == stem_strategy::all_z);
	}

	std::uint32_t termpos_ = 0;
	word_scanner scanner_;
};

}  // namespace analysis
