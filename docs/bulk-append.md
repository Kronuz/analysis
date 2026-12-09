# Bulk append: terms into the caller's buffer

`term_generator::index_text(text, out)` appends every term occurrence of `text` to a
`term_buffer` the caller owns and reuses. Nothing is built per token: no object, no callback, no
allocation once the buffer is warm.

## The buffer

```
bytes_    | t h e | q u i c k | Z?q u i c k | ...       room ...  |
            ^ used_ grows by appends; a dropped word rewinds it
entries_  { end, position, z } per occurrence; term i = bytes [end(i-1), end(i))
word_     scratch for words off the ASCII path (the scanner's string)
```

- **Bytes back to back.** Terms are written in entry order and nothing is left between them, so
  an entry stores only where its bytes end. `bytes_` is a `std::vector<char>` used as room plus a
  count (`used_`): an append is a capacity compare and plain stores, inline. `clear()` resets the
  count and the entries and keeps both allocations.
- **The field is the caller's.** An entry carries no prefix or wdf. `z` marks a stem that Xapian
  writes as `"Z" + prefix + stem` (`stem_strategy::some`'s stems, every `all_z` term), so the
  caller routes it to the field's `Z` twin without spelling or testing a prefix.
- **Appends, never clears.** `index_text` adds after what the buffer holds, so a caller may
  collect several values before it reads the terms.

## The word path

Each word starts at a word character. Two paths, one rule:

1. **ASCII words nothing joins.** The generator copies the run of ASCII word bytes at `p` into
   the buffer's room, lowercased, in the same pass that finds its end: one 256-byte table
   (`detail::ascii_word`) gives the lowercase byte for a word character, 1 for a byte that may
   join or extend a word (every byte of a multi-byte character included), 0 for one that ends
   it. `word_scanner::ascii_word_ends(p, r, end)` then keeps the copy when what follows ends the
   word: the text's end, an ASCII byte that is not a word character, infix (`& ' , . ;`) or
   suffix (`+ #`), or a numeric infix after a non-digit (`word.`, `word,`) unless it is the
   period of a possible acronym (`A.`). Otherwise the copy stays room and the word takes path 2.
2. **Every other word** takes `word_scanner::scan` (acronym, then the per-character rule with
   ignorables, infixes and suffixes) into the buffer's `word_` scratch string, which is appended.
   Its ASCII stretches are appended as runs too.

`emit` turns the bytes appended since a word's start into terms: it drops a word over
`max_word_length` or a stop word under `stop_strategy::all` by rewinding `used_`, takes a
position, and for `some` appends the stem after the word as a positionless `z` entry; for `all`
and `all_z` it replaces the word with its stem. CJK n-grams append the unigram, then the bigram of
the previous and current unigrams from two 4-byte locals.

## Rules (each has a mutant)

| Rule | What breaks without it |
|---|---|
| B1. The ASCII path lowercases as it copies. | Vectors with capitals. |
| B2. The ASCII path stops at a numeric infix after a digit (`3.14`). | Infix vectors and sweep. |
| B3. The ASCII path stops at `A.` (a possible acronym). | Acronym vectors. |
| B4. The ASCII path stops at a letter infix and a suffix byte (table value 1). | `o'clock`, `c++`. |
| B5. `index_text` appends after the buffer's terms. | The buffer test. |
| B6. `clear()` keeps the memory: no allocation per token once warm. | The allocation test. |
| B7. A dropped word rewinds the bytes. | The dropped-words test (its bytes would join the next term). |
| B8. Stems carry `z`. | Every `some`/`all_z` vector. |
| B9. A bigram is the previous unigram, then the current one. | CJK vectors. |

## Borrowed

- One reused token buffer instead of a string per token: Tantivy's `Token.text` is cleared and
  refilled by each `advance()` (src/tokenizer/simple_tokenizer.rs:42-55, tantivy 9e63fc5), and
  its postings writer appends each token's bytes to one reused term buffer
  (src/postings/postings_writer.rs:139-151). Lucene's `CharTermAttributeImpl` keeps one growing
  `termBuffer` (analysis/tokenattributes/CharTermAttributeImpl.java:32-65, lucene 9983b7c), and
  `Analyzer.tokenStream` reuses a field's components across documents (analysis/Analyzer.java:183-197).
  Here the reuse goes one step further: the whole document's terms share one caller-owned
  buffer, so the reader sees them all at once instead of one per callback.
- A token's text copied as one run: Lucene's `StandardTokenizerImpl.getText` copies the matched
  span with one `copyBuffer` (analysis/standard/StandardTokenizerImpl.java:723-725), and
  Tantivy's `SimpleTokenizer` pushes the whole `[offset_from, offset_to)` slice
  (simple_tokenizer.rs:47-50).
- An ASCII fast track for case folding: Tantivy's `LowerCaser` lowercases ASCII tokens in place
  and decodes only the rest (src/tokenizer/lower_caser.rs:59-64).
