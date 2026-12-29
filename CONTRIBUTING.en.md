<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Contributing

[中文](CONTRIBUTING.md)

## Purpose and method

This project runs Apple's Metal natively on Qualcomm's Adreno GPUs, behaving as on a real Mac and using the GPU's own capabilities in full. It is the graphics driver of [native macOS on the OnePlus Pad 2 Pro](https://github.com/yzddmr6/onepluspad-2pro-macos) (the main repository below); its process, checks and review standard are the main repository's, and the two are revised together. Every change removes one gap between this driver and one of two references:

- **Metal behaviour reference**: Apple's Metal documentation, shading language specification and feature set tables, and the driver of a real Mac under the same macOS version — what Metal.framework and the system's components call, and the results they expect.
- **Hardware behaviour reference**: the registers and instructions of Adreno, read through Mesa (Turnip, ir3) and Linux's msm driver. Limits there that are policy are not references; keep only those the hardware's specification requires.

We work from first principles: state the gap as a concrete difference from a reference, and derive the change from citable facts — a register, a specification clause, a line of a driver, the input a stock component reads — not from whatever made the symptom go away. We apply Occam's razor: take the change with the least mechanism and delete every line the fix does not need. We fix at the root-cause layer: the first divergence from the reference, in the module that owns it. Ten lines at the origin beat five hundred that compensate for a symptom, and we would rather ship a release later than merge a workaround.

Four questions frame every change, from the plan to the pull request:

1. **What is the gap, and is it worth closing?** What an application or a user loses, with evidence (logs, a shader or program that reproduces it, measurements or a concrete source defect). If no loss can be named, do not make the change. The result must work end to end; when a prerequisite is missing, the prerequisite is the work. Without a root cause, an issue with evidence helps more than a pull request.
2. **Where does the gap begin?** See [Before writing code](#before-writing-code).
3. **What is the least mechanism needed?** See [Design rules](#design-rules).
4. **How do we know it works?** See rule 6, [Regression and performance](#regression-and-performance) and [Self-review](#self-review-before-opening-a-pull-request).

The rules govern what we merge, not your tools or method. Where judgement is needed they say what to weigh, and a design that departs from the reference is welcome when the pull request shows why the reference does not apply.

## Before writing code

**Choosing a problem.** Maintainers file the defects they have located and the work they plan as issues whose titles begin with `[Task]` ([maintainer issues](https://github.com/yzddmr6/TurnipMetal/issues?q=is%3Aissue+is%3Aopen+author%3Ayzddmr6)), each stating the root cause or gap, references, a proposed fix and acceptance criteria. Choose from these first. Anyone may take one: leave a comment on the issue and start, with no need to wait for assignment. An issue someone has already taken stays open to others; read its progress first, and you may work together. Open a draft pull request linked to the issue early so that others can see the progress.

Most rework on past pull requests came from code written before its reference was found. Do three things first and record the results in your plan.

1. **Find the reference.** For Metal's behaviour, find the clause of the documentation, the specification or the feature set tables, or establish what Metal.framework and a real Mac's driver do. For the hardware's, read the Mesa that [`pins/mesa.lock.toml`](pins/mesa.lock.toml) names and note the file and line of every register, bit, instruction limit and alignment you will use. Record the reference before writing code; sources looked up afterwards to justify a comment are where wrong citations come from.
2. **Check for overlap.** Search open pull requests, including drafts, open issues and [Not supported](docs/ARCHITECTURE.en.md#not-supported); what upstream Mesa has already fixed is brought in as the upstream commit. If someone is already on it, build on that work or comment there.
3. **Find what this repository already has.** Search for the register names, NIR instructions and helpers involved, and read the owning module ([Architecture](docs/ARCHITECTURE.en.md)). Extend existing code and follow the precedent of earlier changes of the same kind.

Then write a short plan answering the four questions with these references, run `tools/pr-check --plan <file>`, and give its output to a fresh session to challenge before you edit code. Open a [design issue](.github/ISSUE_TEMPLATE/design.yml) instead, and wait for a reply, when any question cannot be answered with concrete evidence, the change exceeds about 300 changed non-test lines or two modules, or it widens a security or containment boundary. A change of one of the three interfaces, `gpu_abi.h`, `shader_abi.h` and `kernel/GpuHardware.h`, also starts with a design issue.

## Design rules

Each rule gives its reason and a way to check your own change; the main repository's [examples](https://github.com/yzddmr6/onepluspad-2pro-macos/blob/dev/docs/contributing-examples.en.md) show each with code from real pull requests.

1. **Fix where the gap begins, using the facts the system already reports.** A fix above the origin — a translation layer, a vote, a retry, a heuristic, a special case for one application — must grow with every new symptom; a fix at the origin closes the whole class. The hardware, Mesa and Metal.framework often give directly what such code would guess: a timestamp, a completion interrupt, the registers a shader takes, a usage flag of a descriptor. *Check:* name the reference line your change makes us match. If you cannot, or your code compensates for a behaviour instead of removing its cause, ask "why" one layer further down. Before writing an estimator, timing window or classifier, search Mesa and Metal's interfaces for a field that already carries the answer.
2. **Every number has a source, with the source's value and meaning.** Delays, timeouts, retry counts, poll intervals, thresholds and limits decide behaviour as much as code does, and a wrong one fails only where nobody tested. *Check:* cite each new number's source (file and line of Mesa or the Linux driver, clause of the Metal specification or feature set tables) and confirm it has the same value and role there; the compiler's limit on temporaries is not the number of registers the hardware has. A value measured once on one device, or taken from another chip or project, is not a source. A limit below the hardware's capability, like any deliberate departure from the source, needs a hardware reason in a comment.
3. **One path: no switch, mode or fallback the reference lacks.** Each switch doubles the states to test and usually means the deciding fact has not been found. *Check:* for each new environment variable, configuration key, mode, debug file, fallback path or recovery state machine, name the fact that decides it: if the code can read it, read it; if it is fixed, implement that one behaviour; if it is unknown, find it out first. Handle only failures that occur in the real system: say how each error path is reached, and fail cleanly with a clear message. What cannot be done is refused or not reported as supported, never approximated.
4. **One fact, one implementation, in the module that owns it.** Copies drift apart, and work in the wrong layer duplicates or fights the owner. *Check:* a chip's parameters belong to Mesa, what the kernel needs of a GPU to `kernel/GpuHardware.h`, the translation of shaders to `compiler/`, command streams to `backend/` and Metal's objects to `driver/`; what the kernel, Mesa or Metal.framework already knows is not kept a second time. Extend the existing helper or hardware path instead of writing a second; where `mesa/` already has a patch, change that patch instead of stacking another on it. Nothing in this repository names a board or special-cases an application.
5. **No compatibility or migration code for older versions.** The kernel part and the driver bundle ship together and promise nothing when mixed with other versions. *Check:* does any line exist only because of an older kernel, driver or cache? When `gpu_abi.h` changes in a way that a kernel and a driver built apart would not both understand, raise `GpuAbiVersion` instead of handling both.
6. **Tests and claims must be able to fail.** A test that cannot fail proves nothing yet costs upkeep; a description that says more than the diff misleads the review. *Check:* for each new test, name the defect it would catch and confirm it fails on the old code or on a plausible mistake; asserting that a configuration value equals itself does not qualify. Match evidence to the problem: a deterministic bug needs a unit test and review; an intermittent one, a reproducer and repeated counts; a performance change, the measurements under [Regression and performance](#regression-and-performance). A test that takes a GPU is a conformance case. Back each sentence of the description with a line or a measurement, test in the project's build environment, and state what was not tested.
7. **Fix the class, not the instance, and do not stack fixes.** A fix limited to the reported case leaves the same cause to surface elsewhere, and a workaround added on top of an earlier one makes the next fix harder. *Check:* define the class by its root cause, not its symptom, and find every place with the same cause (the same instruction sequence, helper, pattern or assumption in other modules); fix them in the same change or list them in the pull request. Once the root cause is fixed, remove the workarounds added for it (delays, retries, slowed polling, special cases) and list what was removed. If the change holds only because of another patch, or needs a later commit to correct itself, return to the root cause and redesign instead of adding a layer; a regression found after merge is fixed at its cause, not with a patch on the earlier fix.

## What is not merged

These lead to a pull request being closed or rewritten.

- A change with no demonstrated loss to an application or a user, or one that cannot work end to end because a prerequisite is missing.
- A workaround above an origin that can be identified.
- A number with no source, or with a source whose value or meaning differs.
- A switch, mode, fallback or state machine the reference does not have.
- Compatibility code for older versions.
- A feature reported as supported but only approximated.
- A performance change without the comparison under [Regression and performance](#regression-and-performance).
- A second implementation of something in this repository or in an open pull request.
- A test that cannot fail, or a description that claims more than the diff and evidence show.
- A wider security or containment boundary without an agreed design issue.
- A change that makes any regression item or any line of the performance comparison worse, or a fix stacked on an earlier fix.
- Anything that breaks the hard rules below.

An unusual design is not on this list. If the reference does not apply — the hardware differs, Metal expects something the reference cannot provide, or the source is wrong — say so with the evidence, and the change will be reviewed on its merits.

## Regression and performance

A change is merged only when it fixes its problem and nothing else gets worse. The pull request shows both.

1. **Host tests.** `tools/pr-check` runs, at each commit, every host test the commit touches; a release runs all of them on the tree it ships and skips none. A new test fails on the code before the change.
2. **On a device.** For a change of `driver/`, `backend/`, `compiler/`, `kernel/`, `mesa/` or the two interfaces, run `metal-conformance` on a device, with every case passing, then test the application or scene the change affects before and after it. A new feature, or anything the driver newly reports, has a conformance case. The pull request names the device and the version of the system, and lists the results and what was not tested.
3. **Performance comparison.** Every change listed under 2 is measured with `metal-bench` before and after it, seven runs each with that driver installed and both built with the same options. `metal-bench --compare before.txt after.txt` exits with 1 when any line got worse; such a change is not merged until it is fixed at the root cause. Paste the output into the pull request. A change made for performance also gives figures of a real application or scene before and after it: state the metric, the tool and the conditions (resolution, power source, starting temperature, background load), measure at least five times per set and report the median and range, and report the related metrics to show the gain did not cost another, such as a shader's instruction count for a shorter compilation, or memory and power for a higher frame rate. [Testing](docs/TESTING.en.md#how-the-performance-figures-are-measured) describes the methods.
4. **Maintainers' regression run.** Before a change goes into `dev`, maintainers repeat 2 and 3 on a device. Before a release, all of the following are done on the commit to be released, and nothing is released that does worse than the last version in any of them: every host test; every conformance case; the performance comparison with the last version's driver; and the main repository's regression run on a device, covering the desktop, applications, sleep and wake, video, frame rate, power and thermal response.

## Self-review before opening a pull request

1. **Hard checks.** Run `tools/pr-check --pr-body <description file>` and fix every FAIL, rewriting commits until none remain; confirm that each commit builds with `tools/build`. It is the main repository's script, fetched at a pinned commit, and runs the mechanical checks, the documentation's links and language pairs among them, and the host tests the commits touch; CHECK lines go to the review. CI runs this same command on every pull request; only a test that needs Apple's files is skipped there, with a NOTE saying so. [Testing](docs/TESTING.en.md) lists the packages the tests need.
2. **Tiered self-review.** Scale the review depth to the change's size and risk:
   - **Lightweight self-review** (single module, `<= 100` effective changed non-test code lines, and no change of concurrency, locks, the lifetime of GPU memory, or an interface or security boundary): full `T1–T6` tables are not required; paste the `tools/pr-check` result (`0 FAIL`) together with a concise root-cause and verification note covering constant sources, single-path behaviour, memory safety, overlap check, and pre-fix failing test verification.
   - **Full adversarial self-review** (`> 100` effective changed non-test code lines, cross-module changes, or any change of concurrency, locks, timers, the lifetime of GPU memory, or an interface or security boundary): give the whole output of `tools/pr-check --review --pr-body <description file>` to a fresh session without the context in which the code was written (preferably a stronger model or one from another vendor, able to open the repository and cited sources), fill in the `T1–T6` adversarial self-review tables per the [review prompt](https://github.com/yzddmr6/onepluspad-2pro-macos/blob/dev/.github/review-prompt.md), and resolve every non-`OK` row until the verdict is `ACCEPT` (or answer remaining objections in the pull request).
3. **Description.** Fill in the [pull request template](.github/pull_request_template.md) and paste the concise self-review note or final `T1–T6` tables into its Self-review section.

Testing on a device is yours to do. Nothing in this repository's documentation authorises a tool or agent to install on, flash or reboot a device.

## Process

### Workflow

- **One gap per pull request** (one topic), based on the latest `dev` and opened against `dev` (`main` holds released versions: it takes `dev` at a release, which is tagged there); a design issue first in the cases listed under [Before writing code](#before-writing-code).
- **Responding to review**: default to evidence or deletion. Before introducing a recovery, retry, timeout or fallback, explain how the failure it guards against happens in the real system. In a revision, list every mechanism added since the previous version.

### Hard rules

These rules have no exceptions:

1. **No bypassing checks.** Never disable or relax a check, test, assertion, compiler warning or security policy to pass, and never change a hash without changing the input it protects.
2. **No dead code or patch-on-patch history.** Leave no commented-out code, `#if 0`, switch reserved "for later" or leftover debug log. History must read as if you got it right the first time: no later commit rewriting lines an earlier one added, no "address review" commits, and no out-of-topic reformatting, renaming or refactoring.
3. **Commit and licence form.** Each commit is one logical change that builds on its own, with an English message (`area: summary`, at most 80 characters, body saying why). Code follows the style of the file it is in; comments say only what the code cannot, why and where a number comes from, in a line or two, with no process, history, dates or test runs and no restatement of the code. Commit under your own identity; AI-assisted work carries a `Co-Authored-By:` trailer with the model's full name and version (for example `Claude Sonnet 4.5 <noreply@anthropic.com>`), and the pull request's AI assistance section names every tool and model that took part and what each did, including one used only for the self-review or the description. A pull request that used AI does not say "None" there or give a vendor or product name alone; `tools/pr-check` checks this. Never add `Signed-off-by:`, `Tested-by:` or `Reviewed-by:` for anyone. Every file carries an SPDX identifier, in the file or in a sibling `.license` file.

### Sources, data and storage

1. **Imported code** keeps its copyright and licence lines, and `NOTICE` names the source. A Mesa patch with somebody else's work has an `Origin:` line with the repository and the commit.
2. **A change of Mesa is a patch** in `mesa/`, listed in `mesa/series`, about one thing, and written so that upstream could take it. The SPDX identifier of a new file is MIT in `kernel/`, `tests/kernel/` and `mesa/`, and BSD-2-Clause-Patent elsewhere.
3. **Never in commits, issues, pull requests or attachments**: Apple's files, such as SDKs, system libraries, shader libraries (metallib) and the AIR taken from them; serial numbers, wireless addresses, per-device calibration and identifiers; credentials, private keys, personal paths and session logs. Scripts that obtain such inputs locally are welcome.

### How pull requests are handled

Maintainers triage pull requests across three ROI tiers:

- **Tier 1 (merged directly, finished by maintainers)**: sound root cause and architectural layer (`tools/pr-check` passing, constants sourced, tests able to fail); minor style, citation, test, or edge-case issues fixable in `<= 15` minutes are merged and polished directly by maintainers without review round-trips.
- **Tier 2 (one structured review)**: sound architectural layer and direction, with `> 15` minutes of rework needed; maintainers post all blockers in one structured pass.
- **Tier 3 (closed and redirected)**: wrong architectural layer, ungrounded delays/retries/polling/switches, missing prior design agreement on oversized changes, or review/audit effort exceeding a clean root-cause implementation; maintainers explain the root cause and close promptly (when the evidence is valuable, maintainers implement a clean root-cause fix and credit `Co-Authored-By:` if code carries over, or `Reported-by:` / `Suggested-by:` otherwise).
- Pull requests that fix a maintainer issue are reviewed first.
- An issue with only evidence (logs, register readings, steps to reproduce) is a good contribution too.
