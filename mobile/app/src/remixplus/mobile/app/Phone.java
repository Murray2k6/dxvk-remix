package remixplus.mobile.app;

import android.content.ContentResolver;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.provider.Settings;

import java.io.File;

/** What this phone can do, and the system settings that make Android load the wrapper. */
final class Phone {
  static final String PERMISSION = "android.permission.WRITE_SECURE_SETTINGS";

  /** The GPU's name, what it lacks to run Remix Plus at all, and which ray tracing hardware the software tracer stands in for. The last two are empty when nothing is missing. */
  private static native String[] gpu();

  /** What the GPU lacks for the desktop version of Remix, for reports. */
  private static native String full();

  private static String[] gpu;

  static synchronized String fullRemix() {
    try {
      graphics();
      return full();
    } catch (Throwable e) {
      return "full Remix: " + e.getMessage() + "\n";
    }
  }

  private Phone() { }

  static synchronized String[] graphics() {
    if (gpu == null) {
      try {
        System.loadLibrary("RemixPlusMobile");
        gpu = gpu();
      } catch (Throwable e) {
        gpu = new String[] { "", "a working copy of the Remix library (" + e.getMessage() + ")", "" };
      }
      if (gpu == null) {
        gpu = new String[] { "", "Vulkan", "" };
      }
    }
    return gpu;
  }

  static boolean canTurnOn(Context c) {
    return c.checkCallingOrSelfPermission(PERMISSION) == PackageManager.PERMISSION_GRANTED;
  }

  static boolean canInstall(Context c) {
    try {
      return Build.VERSION.SDK_INT < 26 || (Boolean) PackageManager.class.getMethod("canRequestPackageInstalls").invoke(c.getPackageManager());
    } catch (ReflectiveOperationException e) {
      return true;
    }
  }

  static boolean hasRoot() {
    for (String p : new String[] { "/system/bin/su", "/system/xbin/su", "/sbin/su", "/product/bin/su", "/debug_ramdisk/su" }) {
      if (new File(p).exists()) {
        return true;
      }
    }
    return false;
  }

  static boolean grantWithRoot(Context c) throws Exception {
    Process p = new ProcessBuilder("su", "-c", "pm grant " + c.getPackageName() + " " + PERMISSION).redirectErrorStream(true).start();
    p.waitFor();
    return canTurnOn(c);
  }

  /** Copies an app's private files and downloads to its copy. Files that are named after the app get the copy's name. */
  static boolean copySavesWithRoot(String from, String to, int uid) throws Exception {
    Process p = new ProcessBuilder("su", "-c", savesScript("/data", from, to, uid)).redirectErrorStream(true).start();
    String said = new String(Patcher.readAll(p.getInputStream()), "UTF-8");
    p.waitFor();
    return said.trim().endsWith("copied");
  }

  static String savesScript(String data, String from, String to, int uid) {
    String rename = "for f; do mv \"$f\" \"${f%/*}/$(printf %s \"${f##*/}\" | sed 's/" + from.replace(".", "\\.") + "/" + to + "/g')\"; done";
    return "set -e; a=" + data + "/data/" + from + "; b=" + data + "/data/" + to + "; test -d $a; test -d $b; am force-stop " + from + "; am force-stop " + to + "\n"
        + "for i in $(ls -A $a); do case $i in lib|cache|code_cache) ;; *) rm -rf \"$b/$i\"; cp -Rp \"$a/$i\" \"$b/$i\";; esac; done\n"
        + "cat > $b/rename.sh <<'END'\n" + rename + "\nEND\n"
        + "find $b -depth -name '*" + from + "*' ! -name '*" + to + "*' -exec sh $b/rename.sh {} +\nrm $b/rename.sh\n"
        + "chown -R " + uid + ":" + uid + " $b; restorecon -RF $b\n"
        + "c=" + data + "/media/0/Android/data; if [ -d $c/" + from + " ]; then mkdir -p $c/" + to + "; cp -R $c/" + from + "/. $c/" + to + "/; fi\necho copied";
  }

  private static boolean runsOnPc() {
    for (String abi : Build.SUPPORTED_ABIS) {
      if (abi.startsWith("x86")) {
        return true;
      }
    }
    return false;
  }

  /** Android loads layers for one app at a time, so this is set each time a game starts. */
  static void turnOnFor(Context c, String packageName) {
    ContentResolver r = c.getContentResolver();
    Settings.Global.putString(r, "gpu_debug_app", packageName);
    Settings.Global.putString(r, "gpu_debug_layers_gles", GameFiles.LIBRARY);
    // A PC's own Vulkan driver cannot call into a library for ARM.
    Settings.Global.putString(r, "gpu_debug_layers", runsOnPc() ? "" : GameFiles.VULKAN_LAYER);
    Settings.Global.putString(r, "gpu_debug_layer_app", "");
    Settings.Global.putInt(r, "enable_gpu_debug_layers", 1);
  }
}
