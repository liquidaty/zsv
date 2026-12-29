# CSV Parser Benchmark: Fast Parser Quoting Modes

Date: 2026-12-29
Platform: Linux x86_64
CPU: AMD EPYC 9R14 (single-threaded)
Estimated disk I/O bandwidth: 9.5 GB/s (sequential read)
Data: 500000 rows x 20 columns, best-of-5 iterations

## Tools

| Tool | Version | Notes |
|------|---------|-------|
| zsv compat | (this repo) | Standard character-by-character parser |
| zsv compat --parallel | (this repo) | Compat parser, multi-threaded |
| zsv fast | (this repo) | SIMD parser, prefix-XOR for quoted blocks |
| zsv fast --parallel | (this repo) | SIMD parser, multi-threaded |
| xsv | 0.13.0 | BurntSushi/xsv |
| xan | 0.56.0 | medialab/xan |
| qsv | qsvlite 0.135.0-mimalloc-self_update-2-2;12.20 | jqnatividad/qsv (qsvlite) |

## Datasets

| Name | Size | Description |
|------|------|-------------|
| unquoted | ~118 MB | No quote characters anywhere |
| sparse_quoted | ~118 MB | ~2% of cells are standard quoted (with commas) |
| standard_quoted | ~127 MB | ~20% of cells are RFC 4180 quoted |
| nonstandard_quoted | ~127 MB | ~27% of cells have mid-cell quotes in unquoted fields plus standard quoted fields |

## Correctness

N/A = produces incorrect results for this dataset.

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | correct | correct | correct | correct | correct | correct | correct |
| sparse_quoted | correct | correct | correct | correct | correct | correct | correct |
| standard_quoted | correct | correct | correct | correct | correct | correct | correct |
| nonstandard_quoted | correct | correct | correct | correct | correct | **incorrect** | correct |
## Results: count (row counting)

### Wall time

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | 0.054s | 0.029s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.024s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.014s** | 0.127s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.033s** | 0.116s |
| sparse_quoted | 0.056s | 0.029s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.026s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.014s** | 0.129s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.037s** | 0.118s |
| standard_quoted | 0.108s | 0.056s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.034s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.018s** | 0.183s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.102s** | 0.171s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.124s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.063s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.124s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.063s** | 0.214s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.167s** |

### Throughput (GB/s)

Disk I/O bandwidth: 9.5 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | 2.11 GB/s | 3.94 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.76 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **8.16 GB/s** | .90 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **3.46 GB/s** | .98 GB/s |
| sparse_quoted | 2.05 GB/s | 3.96 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.41 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **8.20 GB/s** | .89 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **3.10 GB/s** | .97 GB/s |
| standard_quoted | 1.14 GB/s | 2.19 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.62 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **6.84 GB/s** | .67 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **1.20 GB/s** | .72 GB/s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.99 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.96 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.99 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.96 GB/s** | .57 GB/s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.74 GB/s** |

## Results: select (full parse + CSV output)

### Wall time

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.124s** | 0.093s | 0.126s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.084s** | 0.378s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.101s** | 0.238s |
| sparse_quoted | 0.151s | 0.110s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.134s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.088s** | 0.391s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.103s** | 0.251s |
| standard_quoted | 0.301s | 0.194s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.172s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.105s** | 0.487s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.174s** | 0.360s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.346s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.220s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.340s** | 0.221s | 0.557s | N/A | 0.376s |

### Throughput (GB/s)

Disk I/O bandwidth: 9.5 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.92 GB/s** | 1.22 GB/s | .90 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.36 GB/s** | .30 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.13 GB/s** | .48 GB/s |
| sparse_quoted | .76 GB/s | 1.04 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.85 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.30 GB/s** | .29 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.11 GB/s** | .45 GB/s |
| standard_quoted | .40 GB/s | .63 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.71 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.17 GB/s** | .25 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.70 GB/s** | .34 GB/s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.35 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.56 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.36 GB/s** | .55 GB/s | .22 GB/s | N/A | .32 GB/s |
