# Contributing

Verified: 2026-12-21 @ 5a3a55d

From a fresh clone to a merged pull request. The full rules are in [CLAUDE.md](../../CLAUDE.md) and the [maintenance guide](../MAINTENANCE.md), and they apply to people and AI agents alike. This page is the short path through them.

## Your first hour

1. Clone with `--recursive` and follow [Getting started](../manual/getting-started.md).
2. Build `x64-relwithdebinfo-tests` and run the suite. If something fails before you have changed anything, that is worth an issue.
3. Start `Editor.exe` from the build folder and press **Play** on the sample platformer.
4. Read [Architecture overview](Architecture-Overview.md), then the page for the system you want to change.
5. Check the [roadmap](../ROADMAP.md) to see whether the work is already planned.

## The change loop

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    B["branch from master"] --> T["write a failing test"]
    T --> C["make it pass"]
    C --> R["revert the change,<br/>watch it fail"]
    R --> F["restore"]
    F --> D["fix docs the change<br/>made false"]
    D --> P["build all four presets,<br/>run the suite"]
    P --> G["run the three gates"]
    G --> PR["pull request"]
    PR --> CI{"four CI jobs"}
    CI -->|red| C
    CI -->|green| M["maintainer merges"]
```

Building all four presets is not a formality. A missing symbol often appears only when the player links.

## Before you open a pull request

- [ ] The new test fails without the change.
- [ ] `ctest` passes locally, including `-L gl` if you touched rendering.
- [ ] `python scripts/check_determinism_flags.py`, `python scripts/check_docs.py` and `python scripts/wiki.py check` are green.
- [ ] Any page that is now wrong is fixed in the same commit. Search for the old name, not the new one.
- [ ] A new public header or method has a row on its API page.
- [ ] The commit message says why, and what you decided against.

## Things that will be sent back

| Change | Why |
|---|---|
| `Engine/` or `Editor/` including something from `Games/` | A title depends on the engine, never the reverse |
| `float`, a clock, a random number or an allocation in the kernel | It breaks identical results across machines |
| A combat rule written as a kernel constant | Every mechanic is a field a character file sets. See [ADR-011](../adr/ADR-011-mechanics-are-fields.md) |
| A new dependency without a decision record | It needs an ADR and the maintainer's agreement first |
| A fast-math compiler flag, anywhere | Same reason as the kernel rule, and CI rejects it |
| An asset with no licence recorded beside it | It cannot be shipped |
| A second copy of a status table | The roadmap is the only one |

## Changing the documentation

This wiki is written in `docs/wiki/` and copied to GitHub by a script. Do not use GitHub's edit button on a wiki page, because the next publish replaces it.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Edit["edit docs/wiki/Page.md"] --> Check["python scripts/wiki.py check"]
    Check --> Review["pull request"]
    Review --> Merge["merged to master"]
    Merge --> Pub["maintainer runs<br/>python<br/>scripts/wiki.py<br/>publish"]
    Pub --> Wiki["GitHub wiki"]
```

`check` reports documented names that no longer exist in their header, public headers no page covers, and dead links. The API page format it relies on:

```markdown
**Header:** `Engine/src/core/Log.h`

| Member | What it does |
|---|---|
| `SomeType::someFunction(int argument)` | Every name in the first cell must exist in that header. |
```

Rules for prose:

- Say what is true now. No history and no plans.
- If something is unfinished, describe the behaviour a reader will see.
- Bump the `Verified:` line only when you have re-read the page against the code.
- Use Mermaid for diagrams, so that they can be reviewed as text. Break long labels with `<br/>` and copy the first `%%{init` line from another diagram of the same kind. Without it GitHub cuts labels off when the browser is zoomed. The wiki gate checks both.

## Decision records

If your change settles a question that somebody could reasonably answer another way, write `docs/adr/ADR-NNN-<slug>.md` with a recommended default and say what would reverse it. Accepted records are not edited afterwards. The index is [docs/adr](../adr/README.md).
