# Bulk append: tokenizer CPU before and after

`term_generator::index_text(text, term_buffer&)` (docs/bulk-append.md) against the per-token sink
it replaces. On Xapiand's configuration the tokenizer takes 2.61x less CPU per C-wiki document
(after/before 0.383); with an English stemmer and stop words, 1.33x less (0.750). The terms are
the same: every configuration's digest is equal before and after on both corpora.

## Method

- **Sides.** Before: analysis:3f94d05, the per-token sink (`index_text(text, sink, field)`) with
  the bench's `tokenize` and `digest` modes. After: analysis:23cd791, the bulk append. The library
  under the before side is the quest's base, analysis:d72eb65; 3f94d05 adds only the bench modes.
- **Harness.** `bench/ab.sh tokenize CORPUS 50000 5 0.5`: Release builds of both sides
  (`-O3`), run interleaved (before, after) 5 times. Each run reports thread CPU per document, the
  best of five passes after a warming pass. The verdict is the median of the 5 runs per side; the
  job fails unless Xapiand's configuration's median after/before is at most 0.5.
- **Work.** Each document is indexed into a reused buffer (before: a sink that reads each term)
  and every term is read: its size, position and `z` flag are summed into a check value, equal on
  both sides (22110620160 for Xapiand's configuration, 22372963212 for English).
- **Configurations.** Xapiand's: `stem_strategy::some`, no stemmer, no stop words, positions.
  English: `stem_strategy::some`, the English Snowball stemmer and 15 stop words. A new
  generator per document, as Xapiand's `GenerateTerms::text` builds one per value.
- **Corpus.** C-wiki, the first 50,000 documents of speed-floor's sample
  (`sample-50000/wiki.ndjson`, field `text`, 50.4 MB, sha256 `a596a26c8fdf196a...`).
- **Host.** Intel Core i9-9980HK, macOS 15.8.1, Apple clang 17.0.0, under `quiet strict` (its own
  cores while light holds use the others). Job 261209-055016-105760.

## Results

| Configuration | Terms per doc | Before ns/doc | After ns/doc | After/before | Before ns/term | After ns/term |
|---|---:|---:|---:|---:|---:|---:|
| Xapiand's | 169.8 | 9,759.4 | 3,734.5 | 0.383 (2.61x faster) | 57.5 | 22.0 |
| English | 290.7 | 41,127.3 | 30,844.2 | 0.750 (1.33x faster) | 141.5 | 106.1 |

Medians of 5 interleaved runs. Per-run after/before: Xapiand's 0.334, 0.392, 0.375, 0.412,
0.401; English 0.790, 0.771, 0.749, 0.766, 0.721. Every run clears the 0.5 bar on Xapiand's
configuration; the spread (0.33 to 0.41) is mostly the before side's (9,454 to 11,141 ns/doc).

At Xapiand's configuration the saving is 6.0 CPU seconds per million C-wiki documents
(9.76 s to 3.73 s of tokenizer CPU).

The English configuration saves about the same absolute time per document (10.3 us against 6.0
us; it has 1.7x the terms), but the stemmer and stop-word lookups, which this change leaves
alone, keep most of its cost. That split is inferred from the absolute numbers, not profiled.

## Same terms

`bench/ab.sh digest`: one FNV-1a 64 digest per configuration over every term occurrence (term,
wdf, position) as Xapian would write the term (`"Z" + prefix + stem` for a `z` entry), before
and after. The 16 configurations cross the four stem strategies, both stop strategies and CJK
n-grams on and off, with the English stemmer and stop words; the wdf increment (1 or 3), the
prefix (none or `XP`) and positions vary with them.

| Corpus | Job | Result |
|---|---|---|
| C-wiki 50k, `text` | 261209-054959-269a67 | 16 of 16 equal |
| C-logs 200k, `request` | 261209-055001-d25fa5 | 16 of 16 equal |

## How it got there

Light probes on C-wiki 5k, Xapiand's configuration (before: 13,262 ns/doc on that host load):

| Draft | ns/doc | Job |
|---|---:|---|
| Buffer, words through the scanner's string | 9% faster | 261209-051658-a170df |
| Plus the ASCII path (lowercase while finding the end) | 8,272 (1.6x) | 261209-052342-c933a2 |
| Plus one copy per word and the inline byte store | 5,102 (2.6x) | 261209-053634-029724 |

The first draft's profile (261209-051754-d08e64) put 19% in libc++'s out-of-line
`std::string::append` and `memmove`: hence the `std::vector<char>` used as room plus a count.

## Reproduce

```
bench/ab.sh build BEFORE_CHECKOUT
bench/ab.sh tokenize wiki.ndjson 50000 5 0.5
bench/ab.sh digest wiki.ndjson 50000 text
```
