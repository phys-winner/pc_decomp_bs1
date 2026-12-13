"""Compile the real profile helper with the JVM harness's Android logging stub."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def profile_sources(folder):
    sources = [str(ROOT / "android/app/src/org/bioshock/port/NativeProfile.java")]
    log = Path(folder) / "src/android/util/Log.java"
    if not log.is_file() and not (Path(folder) / "android/util/Log.java").is_file():
        log.parent.mkdir(parents=True, exist_ok=True)
        log.write_text("package android.util; public class Log {"
                       "public static int w(String tag,String text){return 0;}}", encoding="utf-8")
        sources.append(str(log))
    return sources
