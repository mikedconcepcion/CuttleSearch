# How the speeds were measured

One machine: Ryzen 5 4600G (6 cores), 32 GB, Windows 11, power plan "High performance". Each comparison ran in one
sitting with the sides in turn, five rounds unless said otherwise, and the figures are medians. Under 1 in the column
"over" means CuttleSearch was faster. The passages are private documents, so the drivers are not in this repository:
take the figures as one careful measurement on one machine, and measure on your own documents before deciding.

## Against Tantivy 0.25.0, in process (2026-12-30)

60,000 passages, the ten best rows, microseconds a query. Both answer the same questions, and every
answer was checked against an exact ranking by its own rules (Tantivy rounds the length of a document).

| | CuttleSearch | Tantivy | over |
|---|---|---|---|
| three words, never searched before | 121 | 75.2 | **1.62** |
| a rare word, never searched before | 5.54 | 2.95 | **1.88** |
| a common word, never searched before | 94.2 | 63.7 | **1.48** |
| three words, again | 59.4 | 74.4 | 0.80 |
| a rare word, again | 1.80 | 3.02 | 0.59 |
| a common word, again | 1.29 | 63.6 | 0.02 |
| building the index, ms | 180 | 296 | 0.61 |

CuttleSearch keeps the scores of a word it has met, so a word searched again costs less; Tantivy computes them each
time. Tantivy's index lives on disk and can be far larger than memory; this one cannot.

## Against Meilisearch 1.60.1, over HTTP (2026-12-26, an earlier build of 1.0.0's engine)

Two collections; one client, a new connection a request; milliseconds. Meilisearch with its default settings.

| | CuttleSearch | Meilisearch |
|---|---|---|
| the smaller collection: half of the searches within | 0.95 | 3.19 |
| 99 of 100 within | 2.44 | 8.28 |
| the larger collection: half of the searches within | 3.57 | 8.10 |
| 99 of 100 within | 8.20 | 40.73 |
| most memory used, smaller and larger | 26 MB, 132 MB | 454 MB, 1,003 MB |
| requests a second, 8 clients, smaller and larger | 1,654, 328 | 1,642, 249 |

Over one kept connection Meilisearch's halves are 2.55 and 7.06 ms. It does much more than this program: typo
tolerance, facets, documents added while it runs, an index on disk.
