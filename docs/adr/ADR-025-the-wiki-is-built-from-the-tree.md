# ADR-025 — The wiki is built from the tree, and the API reference is checked against the headers

**Status.** Proposed 2026-12-21 · recommended default **enacted** (reversible: delete `docs/wiki/`, `scripts/wiki.py` and one CI step)

## 1. Context

The Engine v2 work of December 2026 added a Vulkan ray tracer, C# and WASM
scripting, prefabs, cooked assets, an animation state machine, a project launcher
and a fighter authoring suite. None of it was described outside ADR-024 and
commit messages. The author asked for a GitHub wiki with an API reference and
diagrams, readable by somebody who has never opened the code.

Two standing decisions pull against that. ADR-010 allows one home per fact, and a
GitHub wiki is a second repository with no review, no CI and no record of which
commit it describes. ADR-010 section 9.1 also deleted an earlier API reference
that was 57 hand-written lines nothing checked.

## 2. Decision

1. **The wiki is authored in `docs/wiki/` and published by `scripts/wiki.py`.**
   The GitHub wiki is build output. An edit made there is overwritten.
2. **Division of labour.** The wiki explains how systems work and is the API
   reference. `docs/manual/` stays the home of step-by-step use. ROADMAP stays
   the only home of status; a wiki page describes behaviour, including
   unfinished behaviour, and never a plan.
3. **The API reference is checked, not generated.** `scripts/wiki.py check` fails
   when a documented name is absent from the header its section cites, and when a
   header `Engine/include/Engine.h` exports, or a C# SDK file, is cited by no
   page. It runs in the required CI job beside the documentation gate.
4. **Diagrams are Mermaid.** They review as text and GitHub renders them.
5. **Publishing is a human's command**, not a CI job: it writes outside the
   repository.

## 3. Not chosen

- **Editing on GitHub.** Easiest to start and the one that rots unseen.
- **Doxygen.** It never lists a function that does not exist, which is the
  property wanted, but it documents every private helper equally and explains
  nothing. It also adds a tool to CI.
- **Folding it all into the manual.** The manual answers "how do I use this".
  Adding a reference to those pages would make both harder to find.

## 4. What this does not catch

A description that is wrong about a function that exists. That needs a reader,
and the audit in `docs/MAINTENANCE.md` is the process for it.

## 5. Reversal conditions

- The symbol check produces more suppressions than findings.
- The wiki and the manual are found stating the same fact twice, twice in one
  quarter. Then one absorbs the other.
