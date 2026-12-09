// libFuzzer target: the first byte picks the strategies, the rest is text. Terms are
// non-empty valid UTF-8 within the length cap, and positions strictly increase. Indexing
// appends: a reused buffer that already holds a term keeps it, and the terms after it equal
// those a fresh buffer gets.
#include "analysis.hh"

#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	static snowball::stemmer english("english");
	static const analysis::stopper stop_words{"the", "a", "and"};
	static analysis::term_buffer reused;
	if (size == 0) { return 0; }
	const std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
	auto generator = [&] {
		analysis::term_generator g;
		g.stem = analysis::stem_strategy(data[0] & 3);
		g.stop = analysis::stop_strategy((data[0] >> 2) % 3);
		g.cjk_ngram = data[0] & 0x10;
		g.stemmer = (data[0] & 0x20) ? &english : nullptr;
		g.stop_words = &stop_words;
		g.positions = !(data[0] & 0x80);
		return g;
	};
	analysis::term_buffer fresh;
	generator().index_text(text, fresh);
	std::uint32_t last = 0;
	for (const auto t : fresh) {
		if (t.text.empty() || t.text.size() > 64) { std::abort(); }
		for (const char *p = t.text.data(), *end = p + t.text.size(); p < end;) {
			const char* q = p;
			char32_t c = unicode::next_utf8(q, end);
			std::string back;
			unicode::append_utf8(back, c);
			if (back != std::string_view(p, std::size_t(q - p))) { std::abort(); }  // not valid UTF-8
			p = q;
		}
		if (t.position) {
			if (t.position <= last) { std::abort(); }
			last = t.position;
		}
	}
	reused.clear();
	analysis::term_generator{}.index_text("kept", reused);
	generator().index_text(text, reused);
	if (reused.size() != 1 + fresh.size() || reused[0].text != "kept" || reused[0].position != 1) { std::abort(); }
	for (std::size_t i = 0; i < fresh.size(); ++i) {
		const auto a = fresh[i], b = reused[i + 1];
		if (a.text != b.text || a.position != b.position || a.z != b.z) { std::abort(); }
	}
	return 0;
}
