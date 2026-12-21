# Architecture

Series = label set + sealed Gorilla chunks + sorted head buffer. Append
inserts into head (binary search, duplicate ts overwrites); at chunk size the
head is Gorilla-encoded and sealed. Writes at/before the last sealed
timestamp are rejected — real TSDBs solve this with out-of-order windows and
chunk rewriting; rejecting is the honest, corruption-free subset.

Gorilla encoding follows the paper: first point raw (64+64 bits), then
delta-of-delta classes and XOR value coding with a remembered
leading/trailing window. One deviation: leading zeros capped at 31 (5 bits),
matching the original format.

Selection intersects posting sets from the label inverted index
(`key=value` → series ids). Queries decode only chunks overlapping the range.
`rate()` treats a counter decrease as a restart (adds the post-reset value),
the standard Prometheus-style assumption.

Persistence is a length-prefixed binary snapshot of labels + sealed chunks
(head sealed virtually on save). No WAL, no fsync durability claim.
