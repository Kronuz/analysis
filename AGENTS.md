# AGENTS.md — analysis

## Repo map

```
analysis.hh            term_generator, term_buffer, word_scanner, stopper, is_word_char, is_ngram_char.
cjk/                   analysis::cjk target (CMake alias of analysis_cjk): word segmenter (ICU
                       rules + dictionary): segmenter.hh/.cc, generated tables.hh.
data/cjdict.txt        ICU 78.3's CJ word break dictionary, built into analysis::cjk.
LICENSE-ICU            Notices for the ICU-derived data (tables.hh, cjdict.txt).
test/test.cc           Replays test/vectors (oracle output) and the code-point sweeps.
test/vectors/          termgen.jsonl, termgen-xapiand.jsonl, chars.txt, infix.txt.
fuzz/fuzz_index.cc     libFuzzer: valid UTF-8 terms, bounded length, increasing positions.
bench/bench.cc         MB/s, tokenizer CPU per document, and term digests over a JSON-lines corpus.
bench/ab.sh            Before/after: the same bench at two commits, digests compared, CPU interleaved.
docs/RULES.md          Every tokenization rule (keep in sync with the vectors).
docs/API.md            term_generator, term_buffer, word_scanner, stopper.
docs/bulk-append.md    How terms are appended to the caller's buffer, and its rules.
docs/perf/             Measurements (bulk-append.md: the buffer's before and after).
```

## Invariants

- Behavior equals Xapian's TermGenerator: every vector and sweep passes. The vectors
  come from strata-oracle, which links Xapian; never read Xapian's source to change a
  rule here. Record a new vector instead.
- A term's view is valid until its term_buffer changes. index_text appends and never clears;
  once a buffer has held a document's terms, indexing one as large allocates nothing (the test
  counts allocations).

## Verify a change

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```
