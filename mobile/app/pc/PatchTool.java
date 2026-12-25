import remixplus.mobile.app.AntiCheat;
import remixplus.mobile.app.ApkFiles;
import remixplus.mobile.app.GameFiles;
import remixplus.mobile.app.ManifestEditor;
import remixplus.mobile.app.Patcher;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.file.Files;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Does on a PC what the app does on a phone, with the same code: checks a game and makes a copy with the wrapper.
 * usage: PatchTool LIBRARIES KEYSTORE PASSWORD OUTPUT_FOLDER GAME.apk [SPLIT.apk ...]
 * LIBRARIES is a folder with one subfolder per ABI, or RemixPlusMobile.apk. The output folder must be empty or missing.
 */
public final class PatchTool {
  public static void main(String[] a) throws Exception {
    if (a.length < 5) {
      stop("usage: PatchTool LIBRARIES KEYSTORE PASSWORD OUTPUT_FOLDER GAME.apk [SPLIT.apk ...]");
    }
    List<File> picked = new ArrayList<>();
    for (int i = 4; i < a.length; i++) {
      picked.add(new File(a[i]));
    }
    File output = new File(a[3]);
    File work = Files.createTempDirectory("remixplus").toFile();
    try {
      List<File> apks = ApkFiles.collect(picked, work);
      String name = ManifestEditor.packageName(manifest(apks.get(0)));
      List<AntiCheat.Finding> found = AntiCheat.scan(name, apks);
      if (!found.isEmpty()) {
        for (AntiCheat.Finding f : found) {
          System.err.println(f.product + ", found by: " + f.evidence);
        }
        stop(name + " has anti-cheat or tamper protection, so it stays as it is.");
      }
      GameFiles game = GameFiles.read(apks);
      if (game.abi == null) {
        stop(name + " has no ARM version.");
      }
      KeyStore store = KeyStore.getInstance("PKCS12");
      try (InputStream in = new FileInputStream(a[1])) {
        store.load(in, a[2].toCharArray());
      }
      String alias = store.aliases().nextElement();
      Patcher.patch(apks, output, library(new File(a[0]), game.wrapperAbi), (PrivateKey) store.getKey(alias, a[2].toCharArray()), (X509Certificate) store.getCertificate(alias), new Patcher.Progress() {
        @Override public void at(int percent) { }
      });
      System.out.println("package " + name);
      System.out.println("engine " + game.engine);
    } catch (java.io.IOException e) {
      stop(e.getMessage());
    } finally {
      File[] left = work.listFiles();
      for (File f : left == null ? new File[0] : left) {
        f.delete();
      }
      work.delete();
    }
  }

  private static void stop(String why) {
    System.err.println(why);
    System.exit(1);
  }

  private static byte[] manifest(File apk) throws Exception {
    try (ZipFile zip = new ZipFile(apk)) {
      return zip.getInputStream(zip.getEntry("AndroidManifest.xml")).readAllBytes();
    }
  }

  private static byte[] library(File from, String abi) throws Exception {
    if (from.isDirectory()) {
      File f = new File(from, abi + "/" + GameFiles.LIBRARY);
      if (!f.isFile()) {
        stop(f + " is missing. This game needs the " + abi + " library.");
      }
      return Files.readAllBytes(f.toPath());
    }
    try (ZipFile zip = new ZipFile(from)) {
      ZipEntry e = zip.getEntry("lib/" + abi + "/" + GameFiles.LIBRARY);
      if (e == null) {
        stop(from + " has no " + abi + " library.");
      }
      return zip.getInputStream(e).readAllBytes();
    }
  }
}
