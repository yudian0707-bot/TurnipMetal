<!-- 按 CONTRIBUTING.md 填写对应小节；不适用项写“无 / N/A（附一句原因）”，提交前删除 HTML 注释提示。
Fill in every section per CONTRIBUTING.en.md; write "N/A (one-line reason)" where inapplicable, and remove HTML comments before submitting. -->

关联 issue / Related issue: <!-- 本 PR 解决的 issue，写 Fixes #编号；没有则删除本行 / The issue this fixes, as "Fixes #N"; delete this line if none -->

设计 issue / Design issue: <!-- 关联 RFC 链接（如 #123）；若单模块非测试净改动 <= 300 行且不涉及 gpu_abi.h、shader_abi.h、kernel/GpuHardware.h 或安全边界，写“不适用（单模块内部修复/优化，无边界变更）” / Link (#123), or "N/A (single-module change <= 300 non-test LOC, no interface or security boundary change)" -->

## 现象与根因 / Symptom and root cause

<!-- 1. 应用或用户的损失，附实证（日志、能复现的着色器或程序、实测指标或明确源码行）；
     2. 权威行为参照（Metal 文档或规范条款、功能集表、真 Mac 驱动的行为，或 Mesa 文件:行@commit）；
     3. 系统首次偏离参照的精确位置与所属模块。
     1. What an application or a user loses, with evidence; 2. The Metal clause, a real Mac's behaviour or the line of Mesa; 3. Exact first point of divergence in the owning module. -->

## 改动 / Change

<!-- 1. 修改的模块与核心机制，说明为何是最小的单一路径实现（无参照之外的开关、无出处的延时、无兼容分支）；
     2. 若涉及跨线程共享状态、GPU 内存的生命周期或新增常数，说明锁序、释放边界与常数出处；
     3. 同类排查：按根因列出同一根因的其他位置及处理（本 PR 已修 / 列出待修），以及因根因修复而删除的旧规避（延时、重试、放慢的轮询、特判）。
     1. Owning module and minimal single-path mechanism (no switch beyond the reference, no unsourced delay, no compatibility branch);
     2. Locking order, lifetime of GPU memory and constant sources where applicable;
     3. Same-cause sites: every other place with the same root cause and what was done (fixed here / listed), and the workarounds removed now that the cause is fixed. -->

## 自审 / Self-review

<!-- 按变更规模分级填写（保持高信噪比，勿堆砌冗余表格）：
     • 轻量改动（单模块、<= 100 行非测试代码、无新开关/并发锁/ABI 变更）：粘贴 `tools/pr-check` 结果（0 FAIL），并逐条确认：[常数出处 / 零多余开关 / 并发与内存安全 / 既有代码无重叠]。
     • 中大型或状态机/跨模块改动（> 100 行，或含新增定时常数、跨线程同步、GPU 内存生命周期、安全边界）：运行 `tools/pr-check --review --pr-body <file>` 交独立新会话对抗审查，贴入精炼后的 T1–T6 核查表与最终结论（ACCEPT）。
     Tiered self-review:
     • Tier 1 (single-module, <= 100 non-test LOC, no new flags/locks/ABI): `tools/pr-check` output (0 FAIL) + concise checklist of constant sources, single-path invariant, memory/thread safety, and overlap check.
     • Tier 2 (> 100 non-test LOC, cross-module, concurrency/GPU memory/timers/security): fresh-session `tools/pr-check --review` T1–T6 audit table and ACCEPT verdict. -->

## 验证 / Validation

<!-- 按 CONTRIBUTING「回归与性能」填写：
     • 主机测试：运行的测试；新增测试在修改前的代码上失败、修改后通过；
     • 真机：设备与系统版本；metal-conformance 的结果（N 项通过、0 项失败）；改动涉及的应用或场景修改前后各一次的结果；
     • 未覆盖范围：明确列出本次没有验证的部分。
     Per "Regression and performance" in CONTRIBUTING.en.md:
     • Host tests run; new tests fail before the change and pass after it;
     • On a device: the device and system version; the result of metal-conformance (N passed, 0 failed); the application or scene the change affects, before and after it;
     • Not covered: what this change was not verified on. -->

## 性能对比 / Performance comparison

<!-- • 改动 driver/、backend/、compiler/、kernel/、mesa/ 或两份接口的，贴出 `metal-bench --compare before.txt after.txt` 的输出，不能有变差的行；
     • 以性能为目的的，再给出实际应用或场景的前后数据：指标、工具、条件，每组至少 5 次的中位数与范围，以及相关指标未变差的数据；
     • 不涉及上述目录的（文档、测试、工具），写“不适用”和原因。
     • For a change of driver/, backend/, compiler/, kernel/, mesa/ or the two interfaces, paste the output of `metal-bench --compare before.txt after.txt`, with no line that got worse;
     • For a change made for performance, also a real application or scene before and after it: metric, tool, conditions, median and range of at least five runs per set, and related metrics shown not to regress;
     • Otherwise (documentation, tests, tools) write N/A with the reason. -->

## AI 协助 / AI assistance

<!-- 如实写出参与的每个 AI 工具和模型：完整名称和版本以工具自己显示的为准（如 Claude Sonnet 4.5、GPT-5.2、Gemini 3 Pro），并写明各自做了什么（代码、测试、描述、自审）。用过就要写，只用于 T1–T6 自审或写描述的也算；只写厂商或产品名（“ChatGPT”“Claude”“AI”）不算。须与提交的 Co-Authored-By 尾注一致。完全没用才写“无 / None”。tools/pr-check 会核对。
     Name every AI tool and model that took part, with the full name and version the tool reports (for example Claude Sonnet 4.5, GPT-5.2, Gemini 3 Pro), and what each did (code, tests, description, self-review). Any use counts, including a model that only ran the T1–T6 self-review or drafted this description; a vendor or product name alone ("ChatGPT", "Claude", "AI") is not enough. It must agree with the commits' Co-Authored-By trailers. Write "无 / None" only if no AI was used at all; tools/pr-check checks this. -->

## 来源与许可 / Sources and licensing

<!-- 是否导入第三方源码或 Mesa 补丁（若是，列出来源仓库@commit、原作者、SPDX 许可证及 NOTICE 更新；若为原创实现，写“无外部导入，原创代码采用 <SPDX>”）。
     Imported code or Mesa patches: provenance, licence and NOTICE updates; or "None (original code under <SPDX>)". -->
