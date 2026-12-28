import remixplus.mobile.app.AntiCheat;
import remixplus.mobile.app.ApkFiles;
import remixplus.mobile.app.AppRenamer;
import remixplus.mobile.app.GameFiles;
import remixplus.mobile.app.ManifestEditor;
import remixplus.mobile.app.Patcher;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Does on a PC what the app does on a phone, with the same code: checks a game and makes a copy with the wrapper.
 * usage: PatchTool [--copy NAME] LIBRARIES KEYSTORE PASSWORD OUTPUT_FOLDER GAME.apk [SPLIT.apk ...]
 * --copy makes a second app with that name, which can be installed next to the original. With a blank name, one is made from the game's ID.
 * LIBRARIES is a folder with one subfolder per ABI, or RemixPlusMobile.apk. The output folder must be empty or missing.
 * Data files (OBB) from an .xapk go into its subfolder "obb".
 */
public final class PatchTool {
  public static void main(String[] a) throws Exception {
    String copyName = null;
    if (a.length > 1 && a[0].equals("--copy")) {
      copyName = a[1];
      a = Arrays.copyOfRange(a, 2, a.length);
    }
    if (a.length < 5) {
      stop("usage: PatchTool [--copy NAME] LIBRARIES KEYSTORE PASSWORD OUTPUT_FOLDER GAME.apk [SPLIT.apk ...]");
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
      AppRenamer rename = null;
      if (copyName != null) {
        String last = name.substring(name.lastIndexOf('.') + 1);
        rename = new AppRenamer(name + AppRenamer.SUFFIX, copyName.trim().isEmpty() ? Character.toUpperCase(last.charAt(0)) + last.substring(1) + " Remix" : copyName);
      }
      String installed = rename == null ? name : rename.newPackage;
      Patcher.patch(apks, output, library(new File(a[0]), game.wrapperAbi), starter(new File(a[0])), (PrivateKey) store.getKey(alias, a[2].toCharArray()), (X509Certificate) store.getCertificate(alias), rename, new Patcher.Progress() {
        @Override public void at(int percent) { }
      });
      File[] data = new File(work, "obb").listFiles();
      if (data != null) {
        Files.createDirectories(new File(output, "obb").toPath());
        for (File f : data) {
          Files.move(f.toPath(), new File(output, "obb/" + f.getName().replace(name, installed)).toPath(), StandardCopyOption.REPLACE_EXISTING);
        }
      }
      System.out.println("package " + installed);
      System.out.println("original " + name);
      System.out.println("engine " + game.engine);
    } catch (java.io.IOException e) {
      stop(e.getMessage());
    } finally {
      delete(work);
    }
  }

  private static void delete(File f) {
    File[] inside = f.listFiles();
    for (File i : inside == null ? new File[0] : inside) {
      delete(i);
    }
    f.delete();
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

  /** The code that lets a game start from the home screen. Only the app has it, and a game without it starts from the app. */
  private static byte[] starter(File from) throws Exception {
    File app = from.isDirectory() ? new File(from, "RemixPlusMobile.apk") : from;
    if (!app.isFile()) {
      return null;
    }
    try (ZipFile zip = new ZipFile(app)) {
      ZipEntry e = zip.getEntry("assets/starter.dex");
      return e == null ? null : zip.getInputStream(e).readAllBytes();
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
