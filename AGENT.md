# AGENT.md — notes for AI agents working on this repo

## CHANGELOG.md house style

The changelog is a *summary of user-visible change*, not a paraphrased
commit log. When adding entries:

- Format: [Keep a Changelog](https://keepachangelog.com/) — `## [Unreleased]`
  plus one section per git tag (`0.16`, `0.15`, ...). New work goes under
  `Unreleased` until a release tags it.
- Categories: Added / Changed / Fixed / Removed.
- **Summarize, don't enumerate.** A batch of related commits is usually
  one line ("Stability and robustness improvements and bugfixes from a
  full-codebase review"). Never one bullet per commit.
- **End-user perspective only.** No internal mechanics (thread ownership,
  lock handling, refactor details), no protocol hex values (`SET_GAIN`
  0x04), no function or file names unless the user types them
  (CLI flags like `-Q`, `-r`, `-g` are fine).
- A gain/AGC-style feature cluster collapses to one plain sentence
  ("Gain setting and AGC control now work, compatible with rtl_tcp").
- Behavior changes that clients will notice belong under **Changed**
  (and may be cross-referenced from **Removed**).
- Removals get one short clause, no over-explanation ("The `-D`
  (digital shift) option: never implemented.").
- Keep entries terse — the whole file should stay well under ~100 lines
  per release cycle. Detail lives in commit messages, not here.

## Documentation layout (planned direction)

- `README.md` — to be trimmed to a feature list and headline changes,
  no usage deep-dives or caveats.
- `USAGE.md` — planned new home for usage details and caveats (rate
  selection rules, wire format, testing instructions, ...).
- `CHANGELOG.md` — history of changes, including things the feature
  list does not cover.
- `CODE_REVIEW.md` — **never commit this file.** It is a local,
  untracked review worksheet.

## Commit conventions

- Commit only when the user explicitly asks.
- Small, focused commits; split unrelated changes (e.g. a feature, its
  tests, and an incidental fix are three commits).
- Commit messages end with:
  `Co-Authored-By: Claude Code <noreply@anthropic.com>`

## Testing conventions

- Integration tests need a live Airspy; run them sequentially with
  settle gaps (the device refuses reopen for ~1s after rapid
  open/close).
- Test scratch files go in `tests/tmp` (create with `mkdir -p`; test
  scripts clean up via trap). Never use the system `/tmp`.
- After removing or changing behavior, re-run the affected suites
  (`make test`, `./tests/test_gain_handling.sh`,
  `./tests/test_rate_matrix.sh`, ...) before reporting done.

## Code style notes

- The file uses tab indentation; verify exact whitespace before edits.
- Spaces after argument commas.
- Don't wrap simple lines at 72/80 chars; keep them on one line.