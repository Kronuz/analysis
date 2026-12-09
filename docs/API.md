# analysis API

Everything lives in `analysis.hh`, in namespace `analysis`.

## term_generator

`term_generator` turns text into terms. It holds:

| Member | Default | Meaning |
|---|---|---|
| `stem` | `stem_strategy::some` | `none`: unstemmed terms only. `some`: unstemmed terms plus positionless `Z` stems of words that start with a letter. `all`: stemmed terms only. `all_z`: `Z` stems only. |
| `stop` | `stop_strategy::stemmed` | `none`: index stop words. `all`: drop them. `stemmed`: drop only their `Z` stems. |
| `cjk_ngram` | `false` | Index runs of CJK and similar scripts as unigrams and bigrams. |
| `positions` | `true` | `false`: no term takes a position. |
| `max_word_length` | 64 | In bytes, after lowercasing; longer words are dropped. |
| `stemmer` | `nullptr` | A non-owning `snowball::stemmer*`. `all` and `all_z` index nothing without one. |
| `stop_words` | `nullptr` | A non-owning `analysis::stopper*`. |

`index_text(text, out)` appends the terms of `text` to the `term_buffer` `out`, one per
occurrence, in order, after whatever `out` already holds. The generator keeps no buffers of its
own, so constructing one per call allocates nothing.

Positions continue from `termpos()` across calls. `set_termpos(pos)` sets it, and
`increase_termpos(delta)` (100 by default) leaves a gap, for example between fields.

## term_buffer

The caller's buffer of terms: their bytes back to back in one string, and per occurrence the end
of its bytes, its position and a `z` flag. Reuse one per thread: `clear()` forgets the terms and
keeps the memory, so once a buffer has held as many terms, indexing a document allocates nothing.

```cpp
analysis::term_buffer terms;  // reused across documents
g.index_text(title, terms);
for (const auto t : terms) {  // t.text, t.position (0: none), t.z
	add(t.z ? stems : words, t.text, t.position, weight);
}
terms.clear();
```

A term's `text` views the buffer and stays valid until the buffer changes. `z` marks a stem
that Xapian writes as `"Z" + prefix + stem`: the positionless stems of `stem_strategy::some`
and every term of `all_z`. The field, its prefix and the wdf increment are the caller's, applied
as it reads the terms.

## word_scanner

`word_scanner` is the word rule on its own. `scan(p, end, out)` appends the lowercased word or
acronym starting at `p` to `out` and returns where it ends, so a query parser sees the same
words as the indexer. Set its `cjk_ngram` to the generator's. `word` and `acronym` are the two
halves of `scan`; `acronym` returns `nullptr` and appends nothing when no acronym starts at `p`.

Scanning is linear in the text, including a long `A.B.C.` chain that is not an acronym. The
scanner remembers the last such chain, so call `reset()` if the bytes at the same addresses
change between scans.

## stopper

`stopper` is a set of stop words, matched against lowercased words:

```cpp
analysis::stopper stop{"the", "a", "of"};
g.stop_words = &stop;
```

The tokenization rules themselves are in [RULES.md](RULES.md); how the buffer is filled is in
[bulk-append.md](bulk-append.md).
