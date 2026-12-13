"""Run production watched-log identity, rotation, exit bounds and late text on a JVM."""
import os
import subprocess
import tempfile
import unittest
from tests.java_profile import profile_sources
from pathlib import Path
from tests.test_crash_report_text import ROOT, STUBS
from tests.test_session_log import SOURCES


class CrashSessionIdentityTest(unittest.TestCase):
    def test_identity_rotation_exit_and_late_delivery(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="crash-identity-") as temporary:
            folder = Path(temporary)
            sources = []
            stubs = {k: v for k, v in STUBS.items() if not k.endswith("CrashReportCheck.java")}
            stubs["android/app/ApplicationExitInfo.java"] = SOURCES["android/app/ApplicationExitInfo.java"].replace("REASON_OTHER=13;", "REASON_OTHER=13, REASON_PACKAGE_STATE_CHANGE=15, REASON_PACKAGE_UPDATED=16;")
            watch = (ROOT / "android/app/src/org/bioshock/port/GameWatchActivity.java").read_text(encoding="utf-8")
            start = watch.index("    static ApplicationExitInfo sessionExit(")
            end = watch.index("    private boolean quiet(", start)
            stubs["org/bioshock/port/ExitSelection.java"] = (
                "package org.bioshock.port; import android.app.ApplicationExitInfo; class ExitSelection {"
                + watch[start:end] + "}")
            stubs["org/bioshock/port/IdentityCheck.java"] = r'''
package org.bioshock.port;
import android.content.Context;
import android.app.ApplicationExitInfo;
import java.io.File;
import java.util.Arrays;
class IdentityCheck {
    public static void main(String[] args) throws Exception {
        File dir = new File(args[0]); dir.mkdirs();
        Context context = new Context(new File(dir,"files"));
        File log = new File(dir,"bioshock.log"), one = new File(dir,"bioshock.1.log"), two = new File(dir,"bioshock.2.log");
        CrashReport.write(log,"[session] session A\nframe A\n");
        CrashReport.recordGameStart(context,100);
        CrashReport.rememberSessionLog(context,log);
        assert log.equals(CrashReport.sessionLog(context,100,true));
        assert CrashReport.sessionLog(context,101,true)==null;
        assert log.renameTo(one);
        CrashReport.write(log,"[session] session B\nframe B\n");
        CrashReport.rememberSessionLog(context,log);
        assert one.equals(CrashReport.sessionLog(context,100,true));
        assert one.renameTo(two);
        assert two.equals(CrashReport.sessionLog(context,100,true));
        CrashReport.write(two,"[session] session C\n");
        assert CrashReport.sessionLog(context,100,true)==null;
        CrashReport.write(new File(context.getFilesDir(),"crash-session-log.txt"),log.getAbsolutePath());
        assert CrashReport.sessionLog(context,100,true)==null;
        java.lang.reflect.Field recorded=CrashReport.class.getDeclaredField("startRecorded");
        recorded.setAccessible(true); recorded.setBoolean(null,false);
        CrashReport.recordGameStart(context,0);
        long next=CrashReport.nextGameStart(context,100);
        assert next>100 && next<Long.MAX_VALUE;
        recorded.setBoolean(null,false); CrashReport.recordGameStart(context,0);
        assert next==CrashReport.nextGameStart(context,100);
        ApplicationExitInfo a=new ApplicationExitInfo("game",2,9,200,"signal"),
            b=new ApplicationExitInfo("game",10,0,400,"force stop"),
            watcher=new ApplicationExitInfo("game:watch",2,9,150,"watcher");
        assert ExitSelection.sessionExit(Arrays.asList(b,a,watcher),"game",100,300)==a;
        assert ExitSelection.sessionExit(Arrays.asList(b,watcher),"game",100,300)==null;
        String times=CrashReport.sessionTimes(100,200,true,false);
        assert times.contains("Session started: ") && times.contains("Process ended: ") && times.contains("Reported on the next start.");
        assert CrashReport.sessionTimes(100,0,true,true).contains("Отчёт показан при следующем запуске.");
        assert !CrashReport.sessionTimes(100,0,false,false).contains("Process ended:");
    }
}
'''
            for name, text in stubs.items():
                path = folder / "src" / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
                sources.append(str(path))
            sources.append(str(ROOT / "android/app/src/org/bioshock/port/CrashReport.java"))
            sources.extend(profile_sources(folder))
            java = Path(os.environ["JAVA_HOME"]) / "bin"
            classes = folder / "classes"
            for command in ([str(java / "javac.exe"), "--release", "8", "-encoding", "UTF-8", "-d", str(classes), *sources],
                            [str(java / "java.exe"), "-ea", "-cp", str(classes), "org.bioshock.port.IdentityCheck", str(folder / "run")]):
                result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("game.putExtra(CrashReport.EXTRA_STARTED, started)", watch)
            self.assertIn("CrashReport.sessionLog(this, started, true)", watch)
            self.assertLess(watch.index("text.append(\"\\n\").append(times)"), watch.index("StringBuilder clipboard"))
