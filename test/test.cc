// analysis: Xapian TermGenerator vectors (termgen.jsonl, termgen-xapiand.jsonl) and the
// per-code-point sweeps (chars.txt, infix.txt) recorded by strata-oracle, in argv[1]; the
// term buffer's append, reuse and allocation contract.
#include "analysis.hh"
#include "json.hh"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

// TSan's static runtime defines operator new itself, so there the allocations go uncounted.
#if defined(__SANITIZE_THREAD__)
#define ANALYSIS_TEST_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define ANALYSIS_TEST_TSAN 1
#endif
#endif

// Every allocation of the program, counted.
static std::size_t allocations = 0;

#ifndef ANALYSIS_TEST_TSAN
void* operator new(std::size_t n) {
	++allocations;
	if (void* p = std::malloc(n ? n : 1)) { return p; }
	throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

static int failures = 0;
#define CHECK(cond) \
	do { \
		if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); if (++failures > 30) std::exit(1); } \
	} while (0)

namespace {

using test_json::json;
using test_json::parse;

using termlist = std::map<std::string, std::pair<std::uint32_t, std::vector<std::uint32_t>>>;

// A field as Xapian's TermGenerator takes it: the caller applies the wdf increment and the
// prefix, and a Z stem's term is "Z" + prefix + stem.
struct field_config {
	std::uint32_t wdf_inc = 1;
	std::string prefix;
	bool positions = true;
};

termlist run(analysis::term_generator& g, std::string_view text, const field_config& f = {}) {
	analysis::term_buffer terms;
	g.positions = f.positions;
	g.index_text(text, terms);
	termlist out;
	for (const auto t : terms) {
		auto& e = out[(t.z ? "Z" : "") + f.prefix + std::string(t.text)];
		e.first += f.wdf_inc;
		if (t.position) { e.second.push_back(t.position); }
	}
	return out;
}

std::string show(const analysis::term_buffer& terms) {
	std::string s;
	for (const auto t : terms) { s += (s.empty() ? "" : " ") + std::string(t.z ? "Z" : "") + std::string(t.text) + "@" + std::to_string(t.position); }
	return s;
}

termlist expected(const json& terms) {
	termlist out;
	for (const auto& t : terms.array()) {
		auto& e = out[t.array()[0].str()];
		e.first = std::uint32_t(t.array()[1].num());
		for (const auto& p : t.array()[2].array()) { e.second.push_back(std::uint32_t(p.num())); }
	}
	return out;
}

std::string show(const termlist& t) {
	std::string s;
	for (const auto& [term, e] : t) {
		s += " " + term + ":" + std::to_string(e.first) + "@";
		for (auto p : e.second) { s += std::to_string(p) + ","; }
	}
	return s;
}

std::string terms_of(std::string_view text, bool ngram = false) {
	analysis::term_generator g;
	g.cjk_ngram = ngram;
	std::string out;
	for (const auto& [term, e] : run(g, text)) { out += (out.empty() ? "" : " ") + term; }
	return out;
}

std::string utf8(char32_t c) {
	std::string s;
	unicode::append_utf8(s, c);
	return s;
}

std::vector<std::string> lines(const std::string& path) {
	std::ifstream in(path);
	CHECK(in.good());
	std::vector<std::string> out;
	for (std::string l; std::getline(in, l);) { out.push_back(l); }
	return out;
}

}  // namespace

int main(int argc, char** argv) {
	if (argc != 2) {
		std::fprintf(stderr, "usage: analysis_test VECTORS_DIR\n");
		return 2;
	}
	const std::string dir = argv[1];
	snowball::stemmer english("english");
	const analysis::stopper stop_words{"the", "a", "an", "and", "of", "to", "in", "is", "it", "over"};
	std::size_t vectors = 0;

	// TermGenerator with an English stemmer, per stem strategy, with and without n-grams.
	for (const auto& line : lines(dir + "/termgen.jsonl")) {
		const char* p = line.c_str();
		json r = parse(p);
		analysis::term_generator g;
		g.stemmer = &english;
		const std::string& stem = r["stem"].str();
		g.stem = stem == "none" ? analysis::stem_strategy::none : stem == "some" ? analysis::stem_strategy::some
		       : stem == "all"  ? analysis::stem_strategy::all  : analysis::stem_strategy::all_z;
		g.cjk_ngram = r["cjk_ngram"].boolean();
		auto got = run(g, r["text"].str());
		auto want = expected(r["terms"]);
		if (got != want || g.termpos() != std::uint32_t(r["termpos"].num())) {
			std::fprintf(stderr, "termgen %s ngram=%d: %s\n  got: %s\n want: %s\n", stem.c_str(), g.cjk_ngram, r["text"].str().c_str(), show(got).c_str(), show(want).c_str());
			CHECK(false);
		}
		++vectors;
	}

	// Xapiand's configurations: prefixes, wdf increments, positionless, stop strategies.
	for (const auto& line : lines(dir + "/termgen-xapiand.jsonl")) {
		const char* p = line.c_str();
		json r = parse(p);
		analysis::term_generator g;
		g.stem = analysis::stem_strategy(int(r["stem"].num()));
		g.stop = analysis::stop_strategy(int(r["stop"].num()));
		if (r["stemmer"].boolean()) { g.stemmer = &english; }
		if (r["config"].str() != "defaults") { g.stop_words = &stop_words; }
		const field_config f{std::uint32_t(r["wdf_inc"].num()), r["prefix"].str(), r["positions"].boolean()};
		auto got = run(g, r["text"].str(), f);
		auto want = expected(r["terms"]);
		if (got != want || g.termpos() != std::uint32_t(r["termpos"].num())) {
			std::fprintf(stderr, "termgen-xapiand %s: %s\n  got: %s\n want: %s\n", r["config"].str().c_str(), r["text"].str().c_str(), show(got).c_str(), show(want).c_str());
			CHECK(false);
		}
		++vectors;
	}

	// Every code point doubled: not a word character, a word character, or an n-gram one.
	std::size_t code_points = 0;
	for (const auto& line : lines(dir + "/chars.txt")) {
		std::istringstream in(line);
		std::uint32_t first, last;
		std::string cls;
		in >> first >> last >> cls;
		for (std::uint32_t c = first; c <= last; ++c, ++code_points) {
			if (c >= 0xD800 && c <= 0xDFFF) { continue; }
			std::string text = utf8(c) + utf8(c);
			analysis::term_generator g;
			g.cjk_ngram = true;
			const std::size_t n = run(g, text).size();
			const std::string got = n == 0 ? "none" : n == 1 ? "word" : n == 2 ? "cjk" : "other";
			if (got != cls) {
				std::fprintf(stderr, "U+%04X: %s, want %s\n", c, got.c_str(), cls.c_str());
				CHECK(false);
			}
		}
	}

	// Every non-word code point between letters and digits, as a suffix, and in acronyms.
	std::map<std::uint32_t, std::string> infix;
	std::set<std::uint32_t> acronym;
	for (const auto& line : lines(dir + "/infix.txt")) {
		std::istringstream in(line);
		std::string kind;
		std::uint32_t c;
		in >> kind >> c;
		if (kind == "acronym") {
			acronym.insert(c);
		} else {
			infix[c] = line.substr(line.find('['));
		}
	}
	const std::string plain = "[a b] [1 2] [1 a] [1 a] [a b] [c] [c] [c] [a b]";
	for (char32_t c = 0; c <= unicode::max_code_point; ++c) {
		if (c >= 0xD800 && c <= 0xDFFF) { continue; }
		const std::string s = utf8(c);
		if (analysis::is_word_char(c)) {
			const std::string low = utf8(unicode::tolower(c));
			const bool is_acronym = terms_of(s + "." + s + ".") == low + low;
			if (is_acronym != acronym.count(c)) {
				std::fprintf(stderr, "U+%04X: acronym %d\n", unsigned(c), is_acronym);
				CHECK(false);
			}
			continue;
		}
		std::string got;
		for (auto [l, r] : {std::pair{"a", "b"}, {"1", "2"}, {"a", "1"}, {"1", "a"}, {"A", "B"}}) { got += "[" + terms_of(l + s + r) + "] "; }
		for (int n : {1, 3, 4}) {
			std::string w = "C";
			for (int i = 0; i < n; ++i) { w += s; }
			got += "[" + terms_of(w + " ") + "] ";
		}
		got += "[" + terms_of("A" + s + "B" + s + " ") + "]";
		auto it = infix.find(c);
		const std::string& want = it == infix.end() ? plain : it->second;
		if (got != want) {
			std::fprintf(stderr, "U+%04X: %s, want %s\n", unsigned(c), got.c_str(), want.c_str());
			CHECK(false);
		}
	}

	// Positions continue across calls; increase_termpos leaves a gap.
	analysis::term_generator g;
	run(g, "one two");
	g.increase_termpos();
	auto second = run(g, "three");
	CHECK(second["three"].second == std::vector<std::uint32_t>{103});

	// The public word scanner collects one lowercased word or acronym and says where it ends.
	{
		analysis::word_scanner ws;
		const std::string_view in = "Obama's U.S.A. c++ x";
		const char* p = in.data();
		const char* const end = p + in.size();
		std::vector<std::string> got;
		while (p < end) {
			const char* q = p;
			if (!analysis::is_word_char(unicode::next_utf8(q, end))) { p = q; continue; }
			std::string w = "<";
			p = ws.scan(p, end, w);
			got.push_back(w);
		}
		CHECK((got == std::vector<std::string>{"<obama's", "<usa", "<c++", "<x"}));
	}

	// Acronym chains: scanning is linear and yields the words of an unmemoized walk.
	{
		// The acronym rule without the failed-chain memory.
		auto reference = [](const char* p, const char* end, std::string& out) -> const char* {
			auto up = [](char c) { return c >= 'A' && c <= 'Z'; };
			if (end - p < 3 || !up(p[0]) || p[1] != '.' || !up(p[2])) { return nullptr; }
			std::string acr(1, char(p[0] - 'A' + 'a'));
			const char* q = p + 1;
			while (end - q >= 2 && q[0] == '.' && up(q[1])) {
				acr.push_back(char(q[1] - 'A' + 'a'));
				q += 2;
			}
			if (q < end && *q == '.') { ++q; }
			if (q < end) {
				const char* r = q;
				if (analysis::is_word_char(unicode::next_utf8(r, end))) { return nullptr; }
			}
			out += acr;
			return q;
		};
		auto words = [&](const std::string& in, bool memo) {
			analysis::word_scanner ws, plain;
			std::string out;
			const char* p = in.data();
			const char* const end = p + in.size();
			while (p < end) {
				const char* q = p;
				if (!analysis::is_word_char(unicode::next_utf8(q, end))) { p = q; continue; }
				if (memo) {
					p = ws.scan(p, end, out);
				} else if (const char* r = reference(p, end, out)) {
					p = r;
				} else {
					p = plain.word(p, end, out);
				}
				out += '|';
			}
			return out;
		};
		std::uint32_t seed = 12345;
		const char alphabet[] = "AAABBb.. x1";
		for (int i = 0; i < 20000; ++i) {
			std::string in(1 + seed % 40, ' ');
			for (char& c : in) {
				seed = seed * 1664525u + 1013904223u;
				c = alphabet[(seed >> 16) % (sizeof alphabet - 1)];
			}
			CHECK(words(in, true) == words(in, false));
			if (failures) { std::fprintf(stderr, "input: %s\n", in.c_str()); break; }
		}

		using clock = std::chrono::steady_clock;
		std::string chain;
		while (chain.size() < 65536) { chain += "A."; }
		chain += "x";
		const auto t0 = clock::now();
		analysis::term_generator tg;
		tg.stem = analysis::stem_strategy::none;
		analysis::term_buffer buf;
		tg.index_text(chain, buf);
		const std::size_t terms = buf.size();
		const double secs = std::chrono::duration<double>(clock::now() - t0).count();
		CHECK(terms == 32768 + 1);   // a, a, ... and x
		CHECK(secs < 0.5);  // the quadratic walk took 1.9 s here
		if (secs >= 0.5) { std::fprintf(stderr, "acronym chain of 64 KiB: %.3f s\n", secs); }
	}

	// The buffer: index_text appends, terms view the buffer's bytes, stems are flagged Z.
	{
		analysis::term_generator tg;
		tg.stemmer = &english;
		analysis::term_buffer buf;
		tg.index_text("Foxes RAN", buf);
		CHECK(show(buf) == "foxes@1 Zfox@0 ran@2 Zran@0");
		tg.index_text("the 3.14", buf);
		CHECK(show(buf) == "foxes@1 Zfox@0 ran@2 Zran@0 the@3 Zthe@0 3.14@4");
		CHECK(buf.size() == 7 && buf[4].text == "the" && buf[1].z && !buf[6].z);
		buf.clear();
		CHECK(buf.empty() && buf.begin() == buf.end());
		tg.positions = false;
		tg.stem = analysis::stem_strategy::all_z;
		tg.index_text("Foxes", buf);
		CHECK(show(buf) == "Zfox@0");
	}

	// Dropped words leave no bytes: a too-long word and stop words drop between kept terms.
	{
		analysis::term_generator tg;
		tg.stem = analysis::stem_strategy::none;
		tg.stop = analysis::stop_strategy::all;
		tg.stop_words = &stop_words;
		analysis::term_buffer buf;
		tg.index_text("Alpha " + std::string(65, 'x') + " the BETA of gamma", buf);
		CHECK(show(buf) == "alpha@1 beta@2 gamma@3");
	}

	// The ASCII path equals the scanner's full rule: random texts over infixes, suffixes,
	// acronyms, digits, and a non-ASCII letter, word by word.
	{
		const std::string alphabet[] = {"a", "B", "Z", "7", "0", "_", ".", ",", ";", "&", "'", "+", "#", " ", "-", "\xC3\x89", "\xE2\x80\x8D", "\xE2\x80\x99", "\xFF"};
		std::uint32_t seed = 54321;
		for (int i = 0; i < 50000 && !failures; ++i) {
			std::string in;
			for (std::size_t n = 1 + seed % 24; n--;) {
				seed = seed * 1664525u + 1013904223u;
				in += alphabet[(seed >> 16) % std::size(alphabet)];
			}
			analysis::word_scanner ws;
			std::string want, w;
			for (const char *p = in.data(), *end = p + in.size(); p < end;) {
				const char* q = p;
				if (!analysis::is_word_char(unicode::next_utf8(q, end))) { p = q; continue; }
				w.clear();
				p = ws.scan(p, end, w);
				want += w + "|";
			}
			analysis::term_generator tg;
			tg.stem = analysis::stem_strategy::none;
			analysis::term_buffer buf;
			tg.index_text(in, buf);
			std::string got;
			for (const auto t : buf) { got += std::string(t.text) + "|"; }
			CHECK(got == want);
			if (got != want) { std::fprintf(stderr, "input: %s\n  got: %s\n want: %s\n", in.c_str(), got.c_str(), want.c_str()); }
		}
	}

	// No per-token allocation: once the buffer has held a text's terms, indexing it again into
	// the cleared buffer, with a new generator each time, allocates nothing.
	{
		const std::string text = "The quick brown FOXES jumped over U.S.A. 3,141.59 c++ o'clock "
		                         "na\xC3\xAFve \xCE\x9A\xCE\xB1\xCE\xBB\xCE\xB7 \xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97 "
		                         "\xE6\x97\xA5\xE6\x9C\xAC caf\xE9 " + std::string(80, 'z') + " the end";
		analysis::term_buffer buf;
		auto index = [&] {
			analysis::term_generator tg;
			tg.cjk_ngram = true;
			tg.stemmer = &english;
			tg.stop_words = &stop_words;
			buf.clear();
			tg.index_text(text, buf);
		};
		index();
		const std::size_t terms = buf.size();
		[[maybe_unused]] const std::size_t before = allocations;
		for (int i = 0; i < 3; ++i) { index(); }
		CHECK(terms > 30 && buf.size() == terms);
#ifdef ANALYSIS_TEST_TSAN
		std::fprintf(stderr, "allocation check: skipped under TSan\n");
#else
		CHECK(allocations == before);
		if (allocations != before) { std::fprintf(stderr, "%zu allocations for %zu terms\n", allocations - before, 3 * terms); }
#endif
	}

	std::printf("analysis: %zu vectors, %zu code points: %s\n", vectors, code_points, failures ? "FAILED" : "ok");
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
