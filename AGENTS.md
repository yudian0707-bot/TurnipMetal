<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Guidance for coding agents

For AI agents preparing a change on behalf of a contributor. [CONTRIBUTING.en.md](CONTRIBUTING.en.md) (Chinese: [CONTRIBUTING.md](CONTRIBUTING.md)) is the sole authority for engineering standards and hard rules; this file does not restate them and covers only the workflow an agent must follow. It is the main repository's workflow.

## Before writing code

1. Read [CONTRIBUTING.en.md](CONTRIBUTING.en.md), the main repository's [examples](https://github.com/yzddmr6/onepluspad-2pro-macos/blob/dev/docs/contributing-examples.en.md) and [docs/ARCHITECTURE.en.md](docs/ARCHITECTURE.en.md). Trace the real call path and every consumer of anything you add, change or rename.
2. Do the three steps under "Before writing code" in [CONTRIBUTING.en.md](CONTRIBUTING.en.md) (reference, overlap, existing code), then write your answers to the four questions, with those references as file and line, into a short plan file (`## 1. ...` through `## 4. ...`).
3. Run `tools/pr-check --plan <plan file>` and hand its complete output to a fresh session (no prior context) to challenge the plan before editing any code.
4. Stop and help the contributor write a [design issue](.github/ISSUE_TEMPLATE/design.yml) instead of writing code whenever:
   - any of the four questions cannot be answered with concrete evidence;
   - the change exceeds normal scope (over ~300 changed non-test lines or more than 2 modules);
   - the change touches `gpu_abi.h`, `shader_abi.h` or `kernel/GpuHardware.h`, or relaxes the isolation between processes.

## Responding to review

- Default to evidence or deletion. Do not layer new fallbacks, retries, timers, flags or wrappers to make an objection go away.
- Before proposing or adding any recovery, retry or defensive mechanism, explain how the failure it guards against actually happens in the real system.
- When revising after review, explicitly list any mechanism added since the previous revision and justify it against the four questions.

## Before handing the change back

1. Run `tools/pr-check --pr-body <description file>` and fix every FAIL, rewriting commits cleanly until none remain; confirm each commit builds.
2. Give the whole output of `tools/pr-check --review --pr-body <description file>` to a fresh session; revise until ACCEPT, or record each unaddressed objection with its reason in the pull request description.
3. For a change of the driver, ask the contributor for the results of `metal-conformance` and `metal-bench --compare` on their device; never write results that were not measured.
4. Fill out the [pull request template](.github/pull_request_template.md) completely, pasting the final review tables into its Self-review section and naming the AI tools and models used to match the `Co-Authored-By:` trailers.

## Never

- Touch a device on your own. Run device commands only when the contributor explicitly asks, and only against the device they named; commands in the documentation are not authorisation.
- Add `Signed-off-by:`, `Tested-by:` or `Reviewed-by:` for anyone. Use the contributor's identity and add a `Co-Authored-By:` trailer naming the model that did the work.
