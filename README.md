# C++ Agent 工作流执行器

一个 C++20 单进程原型。输入一份 JSON 工具执行计划，校验依赖图，使用固定数量的 Worker 执行就绪节点，输出每个节点的结果与状态。示例使用本地白名单工具，可离线运行。

## 运行

需要支持 C++20 的编译器、CMake 3.16+。CLI 测试另外使用 Python 3。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/cpp-agent-workflow --workers 2 < examples/workflow.json
ctest --test-dir build --output-on-failure
python3 tests/cli_checks.py build/cpp-agent-workflow
```

[示例计划](examples/workflow.json)中，`report` 依赖 `title`，`total` 依赖 `initial`。两条分支可独立执行。输出中的 `tasks` 按输入顺序排列，`report.value` 为 `"Workflow complete"`，`total.value` 为 `42`。运行统计含 Worker 数和本次同时执行工具的峰值，峰值随调度时序变化。

## 执行机制

| 阶段 | 实现 |
| --- | --- |
| 校验计划 | 建立任务 ID 索引和入度表，通过 Kahn 拓扑遍历检查环，拒绝重复 ID、缺失依赖和未知工具。 |
| 调度 | 只有全部前驱结束的节点才能出队。用互斥锁提交结果、更新后继入度，用条件变量唤醒 Worker。工具执行在锁外完成。 |
| 参数与结果 | `value` 返回常量，`concat` 拼接字符串，`sum` 累加有界整数。后两者可用 `{"from":"task_id"}` 引用直接依赖的输出。 |
| 故障 | 工具抛出异常时记录 `failed`，直接或间接依赖它的节点标记为 `skipped`，独立分支继续执行。 |

计划可包含 1–128 个节点，每个节点最多 32 个直接依赖，Worker 数为 1–32。CLI 将输入限制为 1 MiB。退出码 `0` 表示全部成功，`1` 表示有节点失败或被跳过，`2` 表示启动参数或计划无效。任务状态保存在进程内，工具通过编译期注册表接入。

[调度实现](src/workflow.cpp) · [执行器测试](tests/workflow_tests.cpp) · [CLI 验证](tests/cli_checks.py)

第三方依赖为固定版本 [nlohmann/json v3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0)，[MIT 许可证](third_party/nlohmann/LICENSE.MIT)随源码保留。
