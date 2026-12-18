# openbinkw32 — Static Analysis (clang-tidy)

## Tool and scope

`clang-tidy` runs in CI on every `src/*.c` file. The checks enabled are
`clang-analyzer-*` and `bugprone-*`, minus the noisy insecure-API and
Windows-header checks listed in `.clang-tidy`. `WarningsAsErrors: '*'` is
set, so any finding fails the `static-analysis` job.

## Choice: NOLINT vs. a committed baseline vs. fixing

Three options were considered for the 55 legacy findings:

1. **Fix them.** Rejected. This is a clean-room reimplementation of a
   shipped DLL. Many findings are false positives on low-level C (pointer
   casts, dead stores, analyzer null-dereference on guarded paths). Fixing
   them risks changing behavior versus the original and is out of scope for a
   safety gate.
2. **Committed baseline file.** Rejected. A baseline keys findings by
   `file:line`, so it breaks on any edit that shifts lines, and it hides
   intent (a reader cannot tell why a line is exempt). It also needs a
   comparison script in CI.
3. **Scoped `NOLINT(check-name)` at the site (chosen).** The suppression
   travels with the code, names the exact check, and stays readable. CI
   still fails on any new finding because `WarningsAsErrors` is `'*'`.

## How to suppress a finding

Use a scoped comment on the offending line:

```c
foo = bar;  // NOLINT(bugprone-assignment-in-if-condition)
```

Rules:

- Always name the check. Never use a bare `NOLINT`.
- Only suppress findings that are reviewed and intentional. A suppression is
  a permanent decision that this line is acceptable.
- If you fix a finding, remove its `NOLINT` so the line stays clean.

## Adding a new check or changing the set

Edit the `Checks:` list in `.clang-tidy`. New checks may surface new
findings; suppress or fix them before merging so CI stays green.
