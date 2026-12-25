package remixplus.mobile.app;

import android.os.Environment;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * The large files that some games keep next to their APK, in Android/obb. Android lets an app that may install others reach that folder,
 * from the next start of the app after the permission was given.
 */
final class DataFiles {
  private DataFiles() { }

  static File shared() {
    return new File(Environment.getExternalStorageDirectory(), "Android/obb");
  }

  static File of(String packageName) {
    return new File(shared(), packageName);
  }

  static boolean reachable() {
    return shared().listFiles() != null;
  }

  static long size(File f) {
    File[] inside = f.listFiles();
    if (inside == null) {
      return f.length();
    }
    long sum = 0;
    for (File i : inside) {
      sum += size(i);
    }
    return sum;
  }

  static long size(String packageName) {
    File f = of(packageName);
    return f.isDirectory() ? size(f) : 0;
  }

  /** The files are called main.VERSION.PACKAGE.obb, so a copy of the game looks for them under its own name. */
  static void copy(File from, String fromPackage, String toPackage, Patcher.Progress progress) throws IOException {
    long total = Math.max(size(from), 1);
    if (Environment.getExternalStorageDirectory().getUsableSpace() < total + (100L << 20)) {
      throw new IOException("Not enough free space for the game's data files. They need " + (total >> 20) + " MB.");
    }
    copy(from, of(toPackage), fromPackage, toPackage, new long[] { 0, total }, progress);
  }

  private static void copy(File from, File to, String fromPackage, String toPackage, long[] done, Patcher.Progress progress) throws IOException {
    if (!to.isDirectory() && !to.mkdirs()) {
      throw new IOException("Android did not allow writing to " + to + ".");
    }
    File[] inside = from.listFiles();
    if (inside == null) {
      throw new IOException("Android did not allow reading " + from + ".");
    }
    for (File f : inside) {
      File out = new File(to, f.getName().replace(fromPackage, toPackage));
      if (f.isDirectory()) {
        copy(f, out, fromPackage, toPackage, done, progress);
        continue;
      }
      if (out.length() != f.length()) {
        File part = new File(to, out.getName() + ".part");
        try (InputStream in = new FileInputStream(f); OutputStream o = new FileOutputStream(part)) {
          byte[] b = new byte[1 << 20];
          long before = done[0];
          for (int n; (n = in.read(b)) > 0;) {
            o.write(b, 0, n);
            before += n;
            progress.at((int) (100 * before / done[1]));
          }
        } catch (IOException e) {
          part.delete();
          throw e;
        }
        if (part.length() != f.length() || (out.exists() && !out.delete()) || !part.renameTo(out)) {
          part.delete();
          throw new IOException("A data file could not be copied completely.");
        }
      }
      done[0] += f.length();
      progress.at((int) (100 * done[0] / done[1]));
    }
  }
}
