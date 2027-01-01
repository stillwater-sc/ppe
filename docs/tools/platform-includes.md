# platform_includes.py: will it compile elsewhere?

Checks that every source file using a Windows, Linux or macOS function also includes the
header that declares it. It runs in CI and takes less than a second.

## Why

An include inside `#ifdef _WIN32` is never compiled on Linux, where this repository is
developed. A missing one shows up only when the Windows CI job fails.

## Provenance

- Added on 2026-08-15
  ([`3fa4931`](https://github.com/stillwater-sc/ppe/commit/3fa4931)) after that mistake had
  broken the Windows build more than once, and extended the same day for headers and
  compiler extensions that not every platform has.

## What it checks

- A file that names a platform function includes that function's header.
- A header that exists on one platform only is included behind a platform guard.
- Compiler-specific extensions are not used where they would break another compiler.

It strips comments and searches the remaining text. It does not parse C++, so it can only
find the functions listed in its own table.

## How to use it

From the top of the repository:

```
$ python3 tools/lint/platform_includes.py
Platform include check OK (39 files)
```

On a problem it names the file and exits with an error. Add the missing include, behind the
right platform guard. To teach it another function, add it to the table at the top of the
script.

CI also rejects non-ASCII characters in C++ sources, with a plain `grep`.
