// Indexes a string field of a JSON-lines corpus (argv[1], first argv[2] documents; the field is
// argv[4], "text" by default). Modes (argv[3]):
//
// speed (default): into a per-document map of terms to wdf and positions (what a
//   Xapian::Document holds); reports MB/s and ns per term for STEM_NONE and STEM_SOME.
// tokenize: the tokenizer alone, into a reused buffer, each term read; reports thread CPU ns per
//   document, best of five passes, for Xapiand's configuration (stem_strategy::some without a
//   stemmer or stop words) and for an English stemmer with stop words.
// digest: one FNV-1a 64 digest per configuration of every term occurrence (term with its prefix,
//   wdf, position) over 16 configurations, to compare two builds' terms.
//
// With ANALYSIS_BENCH_XAPIAN (CMake finds Xapian; off by default) speed also indexes the same texts
// with Xapian::TermGenerator into a Xapian::Document, and before timing checks that, for every
// document, the Document holds exactly the terms, wdfs and positions the map holds.
#include "analysis.hh"

#ifdef ANALYSIS_BENCH_XAPIAN
#include <xapian.h>
#endif

#include <time.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

using Terms = std::unordered_map<std::string, std::pair<std::uint32_t, std::vector<std::uint32_t>>>;

static double best_seconds(const std::function<void()>& pass) {
	double best = 1e300;
	for (int trial = 0; trial < 3; ++trial) {
		auto t0 = std::chrono::steady_clock::now();
		pass();
		best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
	}
	return best;
}

static double thread_cpu_seconds() {
	timespec ts;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

// The field of a call: its wdf increment, term prefix and whether terms take positions.
struct field_config {
	std::uint32_t wdf_inc = 1;
	std::string_view prefix;
	bool positions = true;
};

// Indexes text with g, calling each(term, wdf, position) per term occurrence: the terms land in
// one reused buffer, then each is read back as Xapian's term ("Z" + prefix + stem for a Z stem).
template <class Each>
static void index(analysis::term_generator& g, std::string_view text, const field_config& f, Each&& each) {
	static analysis::term_buffer buf;
	static std::string term;
	buf.clear();
	g.positions = f.positions;
	g.index_text(text, buf);
	if (f.prefix.empty()) {
		for (const auto t : buf) { each(t.z ? (term.assign("Z") += t.text, std::string_view(term)) : t.text, f.wdf_inc, t.position); }
		return;
	}
	for (const auto t : buf) {
		term.assign(t.z ? "Z" : "");
		term += f.prefix;
		term += t.text;
		each(std::string_view(term), f.wdf_inc, t.position);
	}
}

struct fnv {
	std::uint64_t h = 0xcbf29ce484222325ull;
	void bytes(const void* p, std::size_t n) {
		for (std::size_t i = 0; i < n; ++i) { h = (h ^ static_cast<const unsigned char*>(p)[i]) * 0x100000001b3ull; }
	}
};

static int tokenize(const std::vector<std::string>& docs, std::size_t bytes) {
	static snowball::stemmer english("english");
	static const analysis::stopper stop_words{"the", "a", "an", "and", "of", "to", "in", "is", "it", "was", "for", "on", "as", "by", "with"};
	for (const char* config : {"xapiand", "english"}) {
		const bool en = config[0] == 'e';
		std::size_t terms = 0, sum = 0;
		double best = 1e300;
		analysis::term_buffer buf;  // the caller's, reused
		for (int pass = 0; pass < 6; ++pass) {  // the first warms the caches
			terms = 0;
			const double t0 = thread_cpu_seconds();
			for (const auto& d : docs) {
				analysis::term_generator g;  // one per value, as Xapiand's GenerateTerms::text
				if (en) {
					g.stemmer = &english;
					g.stop_words = &stop_words;
				}
				buf.clear();
				g.index_text(d, buf);
				for (const auto t : buf) { sum += t.text.size() + 1 + t.position + t.z; }
				terms += buf.size();
			}
			const double t = thread_cpu_seconds() - t0;
			if (pass) { best = std::min(best, t); }
		}
		std::printf("tokenize %s: %zu docs, %.1f MB, %zu terms, %.1f ns/doc CPU, %.2f ns/term (check %zu)\n", config,
		            docs.size(), double(bytes) / 1e6, terms, best * 1e9 / double(docs.size()), best * 1e9 / double(terms), sum);
	}
	return 0;
}

static int digest(const std::vector<std::string>& docs) {
	static snowball::stemmer english("english");
	static const analysis::stopper stop_words{"the", "a", "an", "and", "of", "to", "in", "is", "it", "get", "http"};
	for (int config = 0; config < 16; ++config) {
		analysis::term_generator g;
		g.stem = analysis::stem_strategy(config & 3);
		g.stop = (config & 4) ? analysis::stop_strategy::all : analysis::stop_strategy::stemmed;
		g.cjk_ngram = config & 8;
		g.stemmer = &english;
		g.stop_words = &stop_words;
		const field_config f{(config & 1) ? 3u : 1u, (config & 2) ? "XP" : "", !(config & 4)};
		fnv h;
		std::size_t terms = 0;
		for (const auto& d : docs) {
			g.set_termpos(0);
			index(g, d, f, [&](std::string_view term, std::uint32_t wdf, std::uint32_t pos) {
				h.bytes(term.data(), term.size());
				h.bytes("", 1);
				h.bytes(&wdf, sizeof wdf);
				h.bytes(&pos, sizeof pos);
				++terms;
			});
			h.bytes(&terms, sizeof terms);
		}
		std::printf("digest %2d: %zu terms, %016llx\n", config, terms, static_cast<unsigned long long>(h.h));
	}
	return 0;
}

#ifdef ANALYSIS_BENCH_XAPIAN
static volatile std::size_t sink;

static Xapian::TermGenerator::stem_strategy xapian_strategy(analysis::stem_strategy s) {
	return s == analysis::stem_strategy::none ? Xapian::TermGenerator::STEM_NONE : Xapian::TermGenerator::STEM_SOME;
}

// True when the Document holds the same terms, wdfs and positions as the map.
static bool same_terms(const Xapian::Document& d, const Terms& t) {
	std::size_t seen = 0;
	for (auto it = d.termlist_begin(); it != d.termlist_end(); ++it, ++seen) {
		auto found = t.find(*it);
		if (found == t.end() || found->second.first != it.get_wdf()) { return false; }
		std::vector<std::uint32_t> positions(it.positionlist_begin(), it.positionlist_end());
		if (positions != found->second.second) { return false; }
	}
	return seen == t.size();
}
#endif

int main(int argc, char** argv) {
	if (argc < 3 || argc > 5) {
		std::fprintf(stderr, "usage: analysis_bench CORPUS_JSONL N [speed|tokenize|digest [FIELD]]\n");
		return 2;
	}
	const std::string mode = argc > 3 ? argv[3] : "speed";
	const std::string key = "\"" + std::string(argc > 4 ? argv[4] : "text") + "\": \"";
	std::vector<std::string> docs;
	std::size_t bytes = 0;
	std::ifstream in(argv[1]);
	for (std::string line; docs.size() < std::stoul(argv[2]) && std::getline(in, line);) {
		auto at = line.find(key);
		if (at == std::string::npos) { continue; }
		at += key.size();
		docs.push_back(line.substr(at, line.find('"', at) - at));
		bytes += docs.back().size();
	}
	if (mode == "tokenize") { return tokenize(docs, bytes); }
	if (mode == "digest") { return digest(docs); }
	snowball::stemmer english("english");
	for (auto strategy : {analysis::stem_strategy::none, analysis::stem_strategy::some}) {
		std::size_t terms = 0;
		const double best = best_seconds([&] {
			terms = 0;
			for (const auto& d : docs) {
				analysis::term_generator g;
				g.stem = strategy;
				g.stemmer = &english;
				Terms doc;
				index(g, d, {}, [&](std::string_view term, std::uint32_t wdf, std::uint32_t pos) {
					auto& t = doc[std::string(term)];
					t.first += wdf;
					if (pos) { t.second.push_back(pos); }
					++terms;
				});
			}
		});
		const char* name = strategy == analysis::stem_strategy::none ? "stem_none" : "stem_some";
		std::printf("%s: %zu docs, %.1f MB, %zu terms, %.1f MB/s, %.1f ns/term\n", name,
		            docs.size(), bytes / 1e6, terms, bytes / 1e6 / best, best * 1e9 / double(terms));
#ifdef ANALYSIS_BENCH_XAPIAN
		Xapian::Stem stem("en");
		Xapian::TermGenerator xg;
		xg.set_stemmer(stem);
		xg.set_stemming_strategy(xapian_strategy(strategy));
		for (const auto& d : docs) {
			analysis::term_generator g;
			g.stem = strategy;
			g.stemmer = &english;
			Terms ours;
			index(g, d, {}, [&](std::string_view term, std::uint32_t wdf, std::uint32_t pos) {
				auto& t = ours[std::string(term)];
				t.first += wdf;
				if (pos) { t.second.push_back(pos); }
			});
			Xapian::Document doc;
			xg.set_document(doc);
			xg.index_text(d);
			if (!same_terms(doc, ours)) {
				std::fprintf(stderr, "%s: Xapian and analysis disagree on a document; the row is void\n", name);
				return 1;
			}
		}
		const double xbest = best_seconds([&] {
			for (const auto& d : docs) {
				Xapian::Document doc;
				xg.set_document(doc);
				xg.index_text(d);
				sink = sink + doc.termlist_count();
			}
		});
		std::printf("%s: Xapian %s, %.1f MB/s (same terms, wdfs and positions on all %zu documents)\n", name, XAPIAN_VERSION,
		            bytes / 1e6 / xbest, docs.size());
#endif
	}
}
