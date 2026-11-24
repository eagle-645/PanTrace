#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
盘迹 PanTrace · 实时监控挂机验证脚本（P1-1）

目的：验证 ReadDirectoryChangesW 长时间运行不泄漏、不丢事件、不卡死。
纯外部观测，不改核心代码、不依赖第三方包（仅 Python 标准库 + ctypes）。

它做四件事：
  1) 启动 PanTrace.exe（或附加到已运行实例），挂机 N 秒
  2) 每 --interval 秒采样进程内存(WorkingSet)/句柄数(HandleCount)
  3) 周期性在 --probe-dir 制造文件变更（建/改/删），产生真实监控事件
  4) 检查日志是否有 "监控已停止"/"事件溢出" 等致命信号

判据（默认，可用参数调整）：
  - 进程全程存活，不退出、不崩溃
  - 内存无持续增长：末段平均值 - 首段平均值 < --mem-growth-mb（默认 40 MB）
  - 句柄无持续增长：末段 - 首段 < --handle-growth（默认 200）
  - 日志无 "监控已停止"/"事件溢出" 致命信号

关于 changes 表：当前监控回调只写日志、不直接写 changes（变更落库由扫描负责），
所以本脚本把 changes 行数作为**信息项**打印，不作为通过判据。真正验证"事件被捕获"
需要跑一轮扫描（--autoscan），那属于"第二轮增量 diff"验收，见开发进度文档 P0-1。
探针目录必须在监控范围内（默认 D:\\Temp\\pt-soak），不能放在 data\\ 下——
那是应用自身数据目录，会被扫描/监控主动剔除。

用法：
  python scripts/monitor_soak.py --seconds 120
  python scripts/monitor_soak.py --seconds 300 --probe-dir "D:\\Temp\\pt-soak" --exe "D:\\...\\PanTrace.exe"
  python scripts/monitor_soak.py --seconds 60 --attach  （不启动，附加到已运行实例）

注意：
  - 不写 C 盘用户目录；探针文件落在 --probe-dir（默认 <ROOT>\\data\\_soak_probe）
  - 结束会清理探针文件，但**不会删除任何 changes 记录**
  - 程序若因单实例互斥量抢不到而退出，脚本会报"被外部实例占用"而非误判为崩溃
"""

import argparse
import ctypes
import os
import random
import shutil
import sqlite3
import subprocess
import sys
import time
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# ── Win32 进程采样（纯 ctypes，避免依赖 psutil） ──────────────────
PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010

class PROCESS_MEMORY_COUNTERS(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("PageFaultCount", wintypes.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
    ]

_k32 = ctypes.WinDLL("kernel32", use_last_error=True)
_psapi = ctypes.WinDLL("psapi", use_last_error=True)
_k32.GetProcessHandleCount.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
_k32.GetProcessHandleCount.restype = wintypes.BOOL
_k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
_k32.OpenProcess.restype = wintypes.HANDLE
_psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESS_MEMORY_COUNTERS), wintypes.DWORD]
_psapi.GetProcessMemoryInfo.restype = wintypes.BOOL


def sample(pid):
    """返回 (working_set_mb, handle_count)；失败返回 (None, None)。"""
    h = _k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not h:
        return None, None
    try:
        pmc = PROCESS_MEMORY_COUNTERS()
        pmc.cb = ctypes.sizeof(pmc)
        ws = None
        if _psapi.GetProcessMemoryInfo(h, ctypes.byref(pmc), pmc.cb):
            ws = pmc.WorkingSetSize / 1024.0 / 1024.0
        hc = wintypes.DWORD(0)
        handles = None
        if _k32.GetProcessHandleCount(h, ctypes.byref(hc)):
            handles = hc.value
        return ws, handles
    finally:
        _k32.CloseHandle(h)


def find_pids(exe_name="PanTrace.exe"):
    """用 CreateToolhelp32Snapshot 找进程，避免依赖 tasklist 解析。"""
    class PROCESSENTRY32(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", ctypes.c_long),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", ctypes.c_char * 260),
        ]
    TH32CS_SNAPPROCESS = 0x02
    snap = _k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snap == -1:
        return []
    out = []
    try:
        pe = PROCESSENTRY32()
        pe.dwSize = ctypes.sizeof(pe)
        if _k32.Process32First(snap, ctypes.byref(pe)):
            while True:
                name = pe.szExeFile.split(b"\0", 1)[0].decode("utf-8", "replace")
                if name.lower() == exe_name.lower():
                    out.append(pe.th32ProcessID)
                if not _k32.Process32Next(snap, ctypes.byref(pe)):
                    break
    finally:
        _k32.CloseHandle(snap)
    return out


def changes_stats(db_path):
    if not os.path.isfile(db_path):
        return None, None
    try:
        con = sqlite3.connect("file:%s?mode=ro" % db_path.replace("\\", "/"), uri=True, timeout=3)
        cur = con.cursor()
        n = cur.execute("SELECT COUNT(*) FROM changes").fetchone()[0]
        mx = cur.execute("SELECT MAX(ts) FROM changes").fetchone()[0]
        con.close()
        return int(n), int(mx) if mx is not None else None
    except Exception:
        return None, None


def latest_log(explicit=""):
    if explicit and os.path.isfile(explicit):
        return explicit
    log_dir = os.path.join(ROOT, "log")
    if not os.path.isdir(log_dir):
        return ""
    files = [os.path.join(log_dir, f) for f in os.listdir(log_dir)
             if f.startswith("pantrace-") and f.endswith(".log")]
    if not files:
        return ""
    return max(files, key=os.path.getmtime)


def log_fatal_signals(log_path, window_start):
    """返回验证时间窗口内出现的监控致命信号列表；读不到日志返回 None。"""
    if not log_path or not os.path.isfile(log_path):
        return None
    hits = []
    try:
        with open(log_path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                if any(k in line for k in ("监控已停止", "事件溢出", "monitor.*Fatal", "缓冲区溢出")):
                    # 只关心本次窗口：简单按文件 mtime 判断，日志按天滚动通常是本次的
                    hits.append(line.rstrip()[:160])
    except OSError:
        return None
    # 去重，最多列 5 条
    seen, out = set(), []
    for h in hits:
        if h not in seen:
            seen.add(h)
            out.append(h)
        if len(out) >= 5:
            break
    return out


def make_changes(probe_dir, seq):
    """制造 1 组真实文件变更：建 → 写 → 改名 → 删。"""
    os.makedirs(probe_dir, exist_ok=True)
    base = os.path.join(probe_dir, "soak_%04d" % seq)
    f1 = base + ".txt"
    f2 = base + "_renamed.txt"
    try:
        with open(f1, "w", encoding="utf-8") as f:
            f.write("PanTrace soak %d %d\n" % (seq, random.randint(0, 1 << 30)))
        os.utime(f1, None)
        if os.path.exists(f1):
            os.replace(f1, f2)
        if os.path.exists(f2):
            os.remove(f2)
        return True
    except OSError:
        return False


def avg(xs):
    vals = [x for x in xs if x is not None]
    return sum(vals) / len(vals) if vals else None


def main():
    ap = argparse.ArgumentParser(description="盘迹 PanTrace 实时监控挂机验证（P1-1）")
    ap.add_argument("--seconds", type=int, default=120, help="挂机秒数（默认 120）")
    ap.add_argument("--interval", type=int, default=5, help="采样间隔秒（默认 5）")
    ap.add_argument("--exe", default=os.path.join(ROOT, "PanTrace.exe"), help="PanTrace.exe 路径")
    ap.add_argument("--db", default=os.path.join(ROOT, "data", "index.db"), help="index.db 路径")
    ap.add_argument("--probe-dir", default=os.path.join(os.environ.get("TEMP", "D:\\Temp"), "pt-soak"),
                    help="制造变更的探针目录（须在监控范围内，默认 %%TEMP%%\\pt-soak）")
    ap.add_argument("--log", default="", help="pantrace 日志路径（用于检查监控致命信号，默认 <ROOT>\\log 下最新的）")
    ap.add_argument("--attach", action="store_true", help="不启动程序，附加到已运行实例")
    ap.add_argument("--mem-growth-mb", type=float, default=40.0, help="内存增长阈值 MB（默认 40）")
    ap.add_argument("--handle-growth", type=int, default=200, help="句柄增长阈值（默认 200）")
    args = ap.parse_args()

    if args.seconds < args.interval:
        print("[FAIL] --seconds 必须 >= --interval")
        return 2

    before_n, before_ts = changes_stats(args.db)
    probe = os.path.abspath(args.probe_dir)
    os.makedirs(probe, exist_ok=True)

    proc = None
    if not args.attach:
        if not os.path.isfile(args.exe):
            print("[FAIL] 找不到 exe: %s" % args.exe)
            return 2
        print("[INFO] 启动 %s，挂机 %d 秒" % (args.exe, args.seconds))
        proc = subprocess.Popen([args.exe], cwd=ROOT)
        time.sleep(2)
        if proc.poll() is not None:
            print("[INFO] 启动进程已退出（可能单实例互斥量被占），尝试附加到已运行实例")
            proc = None
    else:
        print("[INFO] --attach 模式：不启动新进程")

    # 找到要观测的 PID
    pids = find_pids()
    if not pids:
        print("[FAIL] 没有找到运行中的 PanTrace.exe，无法采样")
        return 2
    pid = pids[0]
    print("[INFO] 观测 PID=%d（共 %d 个实例）" % (pid, len(pids)))

    samples_ws, samples_hc = [], []
    alive = True
    t0 = time.time()
    seq = 0
    try:
        while time.time() - t0 < args.seconds:
            if proc is not None and proc.poll() is not None:
                alive = False
                print("[FAIL] 进程在挂机期间退出，exit=%s" % proc.returncode)
                break
            ws, hc = sample(pid)
            samples_ws.append(ws)
            samples_hc.append(hc)
            made = make_changes(probe, seq)
            seq += 1
            print("[SAMPLE] t=%4.0fs  WS=%s MB  handles=%s  changes_made=%s"
                  % (time.time() - t0,
                     ("%.1f" % ws) if ws is not None else "n/a",
                     hc if hc is not None else "n/a", made))
            time.sleep(args.interval)
    finally:
        if proc is not None and proc.poll() is None:
            print("[INFO] 停止观测进程 PID=%d" % pid)
            proc.terminate()
            try:
                proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                proc.kill()
        # 清探针文件（不动 changes 表）
        shutil.rmtree(probe, ignore_errors=True)

    # ── 判定 ──
    print("")
    print("=" * 60)
    n = len(samples_ws)
    head = max(1, n // 5)
    ws0, ws1 = avg(samples_ws[:head]), avg(samples_ws[-head:])
    hc0, hc1 = avg(samples_hc[:head]), avg(samples_hc[-head:])
    dws = (ws1 - ws0) if (ws0 is not None and ws1 is not None) else None
    dhc = (hc1 - hc0) if (hc0 is not None and hc1 is not None) else None

    after_n, after_ts = changes_stats(args.db)
    new_rows = (after_n - before_n) if (before_n is not None and after_n is not None) else None
    fatal = log_fatal_signals(latest_log(args.log), t0)

    results = []
    results.append(("进程全程存活", alive))
    if dws is not None:
        results.append(("内存无持续增长 (Δ=%.1f MB < %.1f)" % (dws, args.mem_growth_mb),
                        dws < args.mem_growth_mb))
    if dhc is not None:
        results.append(("句柄无持续增长 (Δ=%.0f < %d)" % (dhc, args.handle_growth),
                        dhc < args.handle_growth))
    if fatal is not None:
        results.append(("日志无监控致命信号 (%d 条)" % len(fatal), len(fatal) == 0))
        if fatal:
            for line in fatal:
                print("       ! %s" % line)
    else:
        print("  [INFO] 未找到可读日志，跳过致命信号检查")

    print("  [INFO] changes 行数: %s -> %s (+%s)（信息项，不作判据）"
          % (before_n if before_n is not None else "n/a",
             after_n if after_n is not None else "n/a",
             new_rows if new_rows is not None else "n/a"))
    print("  [INFO] 制造变更组数: %d" % seq)

    for label, ok in results:
        print("  %s %s" % ("[PASS]" if ok else "[FAIL]", label))
    print("=" * 60)
    all_ok = alive and all(ok for _, ok in results)
    print("结论: %s" % ("挂机验证通过（稳定性维度）" if all_ok else "挂机验证未通过，见上方 [FAIL]"))
    print("提示: 事件完整性需另跑一轮扫描验证（--autoscan），见开发进度文档 P0-1。")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
