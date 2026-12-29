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
| qsv | qsvlite 0.135.0-mimalloc-self_update-16-16;49.15 | jqnatividad/qsv (qsvlite) |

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
| unquoted | 0.056s | 0.006s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.025s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.004s** | 0.129s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.034s** | 0.118s |
| sparse_quoted | 0.057s | 0.007s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.026s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.005s** | 0.131s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.039s** | 0.119s |
| standard_quoted | 0.110s | 0.010s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.036s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.005s** | 0.184s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.104s** | 0.172s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.124s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.011s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.124s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.011s** | 0.199s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.175s** |

### Throughput (GB/s)

Disk I/O bandwidth: 9.5 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | 2.04 GB/s | 19.05 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.57 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **28.58 GB/s** | .88 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **3.36 GB/s** | .96 GB/s |
| sparse_quoted | 2.01 GB/s | 16.40 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **4.41 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **22.97 GB/s** | .87 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **2.94 GB/s** | .96 GB/s |
| standard_quoted | 1.11 GB/s | 12.31 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.42 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **24.62 GB/s** | .66 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **1.18 GB/s** | .71 GB/s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.99 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **11.23 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.99 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **11.23 GB/s** | .62 GB/s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.70 GB/s** |

## Results: select (full parse + CSV output)

### Wall time

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.126s** | 0.033s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.126s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.032s** | 0.381s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.102s** | 0.240s |
| sparse_quoted | 0.151s | 0.035s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.134s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.032s** | 0.392s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.103s** | 0.253s |
| standard_quoted | 0.302s | 0.047s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.173s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.035s** | 0.489s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.174s** | 0.363s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.346s** | 0.051s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.346s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **0.050s** | 0.558s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **0.381s** |

### Throughput (GB/s)

Disk I/O bandwidth: 9.5 GB/s (sequential read)

| Dataset | zsv compat | zsv compat --parallel | zsv fast | zsv fast --parallel | xsv | xan | qsv |
|---------|------|------|------|------|------|------|------|
| unquoted | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.90 GB/s** | 3.46 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.90 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.57 GB/s** | .30 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.12 GB/s** | .47 GB/s |
| sparse_quoted | .76 GB/s | 3.28 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.85 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.58 GB/s** | .29 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **1.11 GB/s** | .45 GB/s |
| standard_quoted | .40 GB/s | 2.62 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.71 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **3.51 GB/s** | .25 GB/s | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.70 GB/s** | .33 GB/s |
| nonstandard_quoted | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.35 GB/s** | 2.42 GB/s | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **.35 GB/s** | <img src="https://placehold.co/15x15/28a745/28a745.png" width="15" height="15"> **2.47 GB/s** | .22 GB/s | N/A | <img src="https://placehold.co/15x15/f0ad4e/f0ad4e.png" width="15" height="15"> **.32 GB/s** |
