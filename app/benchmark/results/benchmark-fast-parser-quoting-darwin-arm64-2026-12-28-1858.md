# CSV Parser Benchmark: Fast Parser Quoting Modes

Date: 2026-12-28
Platform: Darwin arm64
CPU: Apple M3 Pro (single-threaded)
Estimated disk I/O bandwidth: 11.2 GB/s (sequential read)
Data: 500000 rows x 20 columns, best-of-5 iterations

## Tools

| Tool | Version | Notes |
|------|---------|-------|
| zsv compat | (this repo) | Standard character-by-character parser |
| zsv compat --parallel | (this repo) | Compat parser, multi-threaded |
| zsv fast | (this repo) | SIMD parser, prefix-XOR for quoted blocks |
| zsv fast --parallel | (this repo) | SIMD parser, multi-threaded |
| xsv | 0.13.0 | BurntSushi/xsv |
| xan | 0.54.1 | medialab/xan |
| polars | 2.2.0 | Python polars library (single-threaded, via venv) |
| qsv | qsv 8.1.1-mimalloc | jqnatividad/qsv (qsv) |
| duckdb | v0.10.2 1601d94f94 | Default (multi-threaded, with quote handling) |
| duckdb (QUOTE='') | v0.10.2 1601d94f94 | Multi-threaded, no quote recognition |
| duckdb 1-thread (QUOTE='') | v0.10.2 1601d94f94 | Single-threaded, no quote recognition |

## Datasets

| Name | Size | Description |
|------|------|-------------|
| unquoted | ~118 MB | No quote characters anywhere |
| sparse_quoted | ~118 MB | ~2% of cells are standard quoted (with commas) |
| standard_quoted | ~127 MB | ~20% of cells are RFC 4180 quoted |
| nonstandard_quoted | ~127 MB | ~27% of cells have mid-cell quotes in unquoted fields plus standard quoted fields |

## Correctness

N/A = produces incorrect results for this dataset.

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | polars | qsv | duckdb | duckdb (QUOTE='') | duckdb 1-thread (QUOTE='') |
|---------|------|------|------|------|------|------|------|------|------|------|------|
| unquoted | correct | correct | correct | correct | correct | correct | correct* | correct | correct | correct | correct |
| sparse_quoted | correct | correct | correct | correct | correct | correct | correct* | correct | correct | correct | correct |
| standard_quoted | correct | correct | correct | correct | correct | correct | correct* | correct | correct | correct | correct |
| nonstandard_quoted | correct | correct | correct | correct | correct | **incorrect** | **incorrect*** | correct | correct | correct | correct |

\*polars handles mid-cell quotes in unquoted fields but fails on other
nonstandard patterns (e.g. malformed quoted fields like `"bb"bb"b`).

## Results: count (row counting)

### Wall time

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | polars | qsv | duckdb | duckdb (QUOTE='') | duckdb 1-thread (QUOTE='') |
|---------|------|------|------|------|------|------|------|------|------|------|------|
| unquoted | 0.125s | 0.021s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.017s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.007s** | 0.095s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.024s** | 0.116s | 0.135s | 0.095s | 0.052s | 0.116s |
| sparse_quoted | 0.125s | 0.022s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.021s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.007s** | 0.097s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.030s** | 0.118s | 0.137s | 0.080s | 0.057s | 0.169s |
| standard_quoted | 0.162s | 0.029s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.030s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.009s** | 0.137s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.091s** | 0.132s | 0.179s | 0.098s | 0.064s | 0.190s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.173s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.027s** | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.173s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.027s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.140s** | N/A | N/A | 0.181s | 0.097s | 0.066s | 0.188s |

### Throughput (GB/s)

Disk I/O bandwidth: 11.2 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | polars | qsv | duckdb | duckdb (QUOTE='') | duckdb 1-thread (QUOTE='') |
|---------|------|------|------|------|------|------|------|------|------|------|------|
| unquoted | .91 GB/s | 5.44 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **6.72 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **16.33 GB/s** | 1.20 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **4.76 GB/s** | .98 GB/s | .84 GB/s | 1.20 GB/s | 2.19 GB/s | .98 GB/s |
| sparse_quoted | .91 GB/s | 5.22 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **5.46 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **16.40 GB/s** | 1.18 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **3.82 GB/s** | .97 GB/s | .83 GB/s | 1.43 GB/s | 2.01 GB/s | .67 GB/s |
| standard_quoted | .76 GB/s | 4.24 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.10 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **13.68 GB/s** | .89 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **1.35 GB/s** | .93 GB/s | .68 GB/s | 1.25 GB/s | 1.92 GB/s | .64 GB/s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.71 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.57 GB/s** | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.71 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.57 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.88 GB/s** | N/A | N/A | .68 GB/s | 1.27 GB/s | 1.87 GB/s | .65 GB/s |

## Results: select (full parse + CSV output)

### Wall time

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | polars | qsv | duckdb | duckdb (QUOTE='') | duckdb 1-thread (QUOTE='') |
|---------|------|------|------|------|------|------|------|------|------|------|------|
| unquoted | 0.171s | 0.042s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.103s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.035s** | 0.198s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.080s** | 0.282s | 0.229s | 0.118s | 0.108s | 0.415s |
| sparse_quoted | 0.193s | 0.051s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.108s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.036s** | 0.204s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.085s** | 0.305s | 0.249s | 0.120s | 0.077s | 0.232s |
| standard_quoted | 0.316s | 0.077s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.153s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.046s** | 0.282s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.162s** | 0.414s | 0.308s | 0.149s | 0.087s | 0.249s |
| nonstandard_quoted | 0.356s | 0.082s | 0.357s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.078s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.305s** | N/A | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.329s** | 0.159s | N/A | N/A |

### Throughput (GB/s)

Disk I/O bandwidth: 11.2 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | polars | qsv | duckdb | duckdb (QUOTE='') | duckdb 1-thread (QUOTE='') |
|---------|------|------|------|------|------|------|------|------|------|------|------|
| unquoted | .66 GB/s | 2.72 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **1.11 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.26 GB/s** | .57 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.42 GB/s** | .40 GB/s | .49 GB/s | .96 GB/s | 1.05 GB/s | .27 GB/s |
| sparse_quoted | .59 GB/s | 2.25 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **1.06 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.19 GB/s** | .56 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.35 GB/s** | .37 GB/s | .46 GB/s | .95 GB/s | 1.49 GB/s | .49 GB/s |
| standard_quoted | .38 GB/s | 1.59 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.80 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **2.67 GB/s** | .43 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.76 GB/s** | .29 GB/s | .39 GB/s | .82 GB/s | 1.41 GB/s | .49 GB/s |
| nonstandard_quoted | .34 GB/s | 1.50 GB/s | .34 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.58 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.40 GB/s** | N/A | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.37 GB/s** | .77 GB/s | N/A | N/A |
