"""
ESP32 上行录音统一落盘
======================

职责：
  把 wifi_server 收到的每一段 ESP32 上行语音（合并后的完整 wav）
  统一保存到固定目录，按日期分层，并按时限清理，避免无限增长。

目录结构：
  <ESP32_RECORDING_DIR>/<YYYY-MM-DD>/<YYYYmmdd_HHMMSS_mmm>_<source>.wav
  <ESP32_RECORDING_DIR>/<YYYY-MM-DD>/<同名>.json   # 元数据 sidecar

设计约束：
  1. 本模块任何异常都不得向上抛出，避免影响语音主链路。
  2. 清理只作用于「形如 YYYY-MM-DD 的日期目录」内的 .wav/.json，
     不会误删该根目录下的其它内容。
  3. 开关与保留天数全部来自 config.py / 环境变量。
"""

from __future__ import annotations

import json
import re
import threading
from datetime import datetime, timedelta
from pathlib import Path
from typing import Any, Dict, Optional

import config


_DATE_DIR_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
_SAFE_RE = re.compile(r"[^0-9A-Za-z._-]+")

_lock = threading.Lock()

# 清理节流：同一进程内最短间隔（秒），避免每段录音都扫盘
_PRUNE_INTERVAL_S = 3600.0
_last_prune_ts = 0.0


def base_dir() -> Path:
    """录音根目录。"""
    raw = getattr(
        config,
        "ESP32_RECORDING_DIR",
        str(Path(config.ROOT_DIR) / "data" / "esp32_recordings"),
    )
    return Path(raw).expanduser()


def enabled() -> bool:
    return bool(getattr(config, "ESP32_RECORDING_SAVE", True))


def keep_days() -> int:
    try:
        return int(getattr(config, "ESP32_RECORDING_KEEP_DAYS", 30) or 0)
    except (TypeError, ValueError):
        return 30


def _safe_token(value: Any, default: str = "esp32") -> str:
    token = _SAFE_RE.sub("-", str(value or "")).strip("-._")
    return token or default


def prune_old_recordings(force: bool = False) -> Dict[str, Any]:
    """
    清理超过保留天数的日期目录。

    语义：保留最近 keep_days 天（含今天）；keep_days <= 0 表示不清理。
    """
    global _last_prune_ts

    days = keep_days()
    result: Dict[str, Any] = {
        "enabled": days > 0,
        "keep_days": days,
        "base_dir": str(base_dir()),
        "removed_dirs": [],
        "removed_files": 0,
        "errors": [],
    }
    if days <= 0:
        return result

    root = base_dir()
    if not root.is_dir():
        return result

    cutoff = datetime.now().date() - timedelta(days=days - 1)
    result["cutoff_date"] = cutoff.isoformat()

    for d in sorted(root.iterdir()):
        if not d.is_dir() or not _DATE_DIR_RE.match(d.name):
            continue
        try:
            day = datetime.strptime(d.name, "%Y-%m-%d").date()
        except ValueError:
            continue
        if day >= cutoff:
            continue
        try:
            for f in d.iterdir():
                if f.is_file() and f.suffix.lower() in (".wav", ".json"):
                    f.unlink()
                    result["removed_files"] += 1
            try:
                d.rmdir()
            except OSError:
                pass
            result["removed_dirs"].append(d.name)
        except OSError as e:
            result["errors"].append(f"{d.name}: {e}")

    _last_prune_ts = datetime.now().timestamp()
    return result


def save_recording(
    wav_bytes: bytes,
    source: str = "esp32",
    addr: Optional[Any] = None,
    extra: Optional[Dict[str, Any]] = None,
) -> Optional[Path]:
    """
    保存一段上行语音。

    参数：
      wav_bytes: 完整 wav 字节（含 RIFF 头）
      source:    来源标记，写入文件名，如 "esp32"
      addr:      (ip, port) 或 ip 字符串，写入元数据
      extra:     额外元数据（时长、字节数等）

    返回：保存后的 wav 路径；开关关闭或失败时返回 None（不抛异常）。
    """
    global _last_prune_ts

    if not enabled():
        return None
    if not wav_bytes:
        return None

    try:
        now = datetime.now()
        day_dir = base_dir() / now.strftime("%Y-%m-%d")
        day_dir.mkdir(parents=True, exist_ok=True)

        stamp = now.strftime("%Y%m%d_%H%M%S_") + f"{now.microsecond // 1000:03d}"
        src = _safe_token(source)

        with _lock:
            path = day_dir / f"{stamp}_{src}.wav"
            n = 1
            while path.exists():
                path = day_dir / f"{stamp}_{src}_{n}.wav"
                n += 1

            path.write_bytes(wav_bytes)

            ip = None
            port = None
            if isinstance(addr, (tuple, list)) and addr:
                ip = str(addr[0])
                if len(addr) > 1:
                    port = addr[1]
            elif addr:
                ip = str(addr)

            meta: Dict[str, Any] = {
                "saved_at": now.isoformat(timespec="milliseconds"),
                "source": src,
                "client_ip": ip,
                "client_port": port,
                "wav_bytes": len(wav_bytes),
                "sample_rate": getattr(config, "RECORD_SAMPLE_RATE", None),
                "channels": getattr(config, "RECORD_CHANNELS", 1),
            }
            if extra:
                meta.update(extra)

            path.with_suffix(".json").write_text(
                json.dumps(meta, ensure_ascii=False, indent=1),
                encoding="utf-8",
            )

        if now.timestamp() - _last_prune_ts > _PRUNE_INTERVAL_S:
            prune_old_recordings()

        return path

    except Exception as e:  # noqa: BLE001 —— 绝不打断语音主链路
        print(f"[recording_store] save failed: {type(e).__name__}: {e}")
        return None
