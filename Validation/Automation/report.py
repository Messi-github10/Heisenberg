"""Publish one self-contained JSON result and a readable summary per run."""

import json


LABEL = {"passed": "通过", "failed": "失败", "error": "执行错误", "skipped": "跳过"}


def markdown(data, out):
    lines = [f"# Heisenberg Validation · {LABEL[data['status']]}", "",
             f"`{data['command']}` · {data['started_at']} · [完整结果](report.json)"]
    if "build" in data:
        config = f" · {data['config']}" if data.get("config") else ""
        lines.extend(["", f"构建目录 `{data['build']}`{config}"])
    for name, title in [("unit", "CTest"), ("benchmark", "解码基准"), ("compare", "基准对比")]:
        if name not in data:
            continue
        stage = data[name]
        lines.extend(["", f"## {title} · {LABEL[stage['status']]}", ""])
        if "message" in stage:
            lines.append(stage["message"])
        if "filter" in stage:
            lines.extend([f"用例筛选 `{stage['filter']}`", ""])
        if "counts" in stage:
            counts = stage["counts"]
            lines.append(f"共 {stage['total']} 项，" + "，".join(
                f"{LABEL[key]} {count}" for key, count in counts.items()))
            if stage["issues"]:
                lines.append("")
                for issue in stage["issues"]:
                    lines.append(f"- {LABEL[issue['status']]} `{issue['name']}` ({issue['reason']})")
        if name == "unit" and (out / "unit/ctest.log").exists():
            lines.extend(["", "[CTest 日志](unit/ctest.log)"])
            if (out / "unit/junit.xml").exists():
                lines[-1] += " · [JUnit XML](unit/junit.xml)"
        if "modes" in stage:
            env = stage["environment"]
            lines.extend([f"{env['hardware']['cpu']} · 预热 {env['warmup']} 轮 · 正式 {env['rounds']} 轮",
                          "", f"每种模式每轮 300 次顺读、209 次定位，共验证 {stage['requests']:,} 次正式请求。"
                          "峰值工作集取各轮最大值，其余指标取各轮中位数。",
                          "", "| 模式 | 顺读请求/s | 稳态请求/s | 定位 P95 (µs) | CPU (ms) | 峰值工作集 (MiB) |",
                          "| --- | ---: | ---: | ---: | ---: | ---: |"])
            for mode, row in stage["modes"].items():
                lines.append(f"| {mode} | {row['sequential_fps']:.2f} | {row['steady_fps']:.2f} | "
                             f"{row['seek_p95_us']:g} | {row['cpu_ms']:.2f} | {row['peak_bytes'] / 2**20:.2f} |")
            lines.extend(["", "[环境与摘要](decode/environment.json) · [各轮结果](decode/summary.json) · "
                          "[原始 CSV、进程指标与日志](decode/)"])
        if "changes" in stage:
            lines.extend([f"基线 `{stage['baseline']}`", "", f"本次 `{stage['candidate']}`", "",
                          "百分比为相对基线的变化。吞吐越高越好，耗时和内存越低越好。对比通过表示两份数据可比，性能变化仅供观察。",
                          "", "| 模式 | 顺读吞吐 | 稳态吞吐 | 定位 P95 | CPU 时间 | 峰值工作集 |",
                          "| --- | ---: | ---: | ---: | ---: | ---: |"])
            for mode, metrics in stage["changes"].items():
                values = [row["change_pct"] for row in metrics.values()]
                cells = ["—" if value is None else f"{value:+.2f}%" for value in values]
                lines.append(f"| {mode} | " + " | ".join(cells) + " |")
    return "\n".join(lines) + "\n"


def write(data, out):
    (out / "report.md").write_text(markdown(data, out), encoding="utf-8")
    # History readers should see either a complete report or no report at all.
    temporary = out / "report.json.tmp"
    temporary.write_text(json.dumps(data, indent=2, ensure_ascii=False, allow_nan=False) + "\n",
                         encoding="utf-8")
    temporary.replace(out / "report.json")
