package remixplus.mobile.app;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.PrivateKey;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Makes a copy of a game with the wrapper inside. The first APK is the base. Every APK of a game must carry the same signature, so all of them are signed again. */
public final class Patcher {
  public interface Progress {
    void at(int percent);
  }

  /** The class in the starter's code that Android has to create, see starter/. */
  static final String STARTER = "remixplus.start.Starter";

  private Patcher() { }

  /** The starter is the compiled code of starter/, or null for a game that is only started from the app. */
  public static List<File> patch(List<File> apks, File folder, byte[] library, byte[] starter, PrivateKey key, X509Certificate certificate, Progress progress) throws Exception {
    return patch(apks, folder, library, starter, key, certificate, null, progress);
  }

  /** With a renamer, the result is an app of its own that Android installs next to the original. */
  public static List<File> patch(List<File> apks, File folder, byte[] library, byte[] starter, PrivateKey key, X509Certificate certificate, AppRenamer rename, Progress progress) throws Exception {
    GameFiles game = GameFiles.read(apks);
    if (game.abi == null) {
      throw new IOException("This game has no ARM version.");
    }
    if (game.hasWrapper) {
      throw new IOException("This game already has Remix Plus.");
    }
    if (!folder.isDirectory() && !folder.mkdirs()) {
      throw new IOException("Could not create " + folder);
    }
    long total = 1;
    long done = 0;
    for (File apk : apks) {
      total += apk.length();
    }
    List<File> out = new ArrayList<>();
    for (int i = 0; i < apks.size(); i++) {
      File apk = apks.get(i);
      Map<String, byte[]> files = new HashMap<>();
      byte[] manifest = readFile(apk, "AndroidManifest.xml");
      String provider = null;
      if (i == 0 && starter != null && has(apk, "classes.dex") && ManifestEditor.hasCode(manifest)) {
        int n = 2;                                        // Android reads classes.dex, classes2.dex and so on until one is missing
        while (has(apk, "classes" + n + ".dex")) {
          n++;
        }
        files.put("classes" + n + ".dex", starter);
        files.put(GameFiles.STARTS, new byte[] { '1' });
        provider = STARTER;
      }
      if (rename != null) {
        files.put("AndroidManifest.xml", ManifestEditor.rename(manifest, rename, i == 0, provider));
        if (has(apk, "resources.arsc")) {
          files.put("resources.arsc", AppRenamer.resources(readFile(apk, "resources.arsc"), ManifestEditor.packageName(manifest), rename.newPackage));
        }
      } else if (i == 0) {
        files.put("AndroidManifest.xml", ManifestEditor.allowLayers(manifest, provider));
      }
      if (i == game.libraryApk) {
        files.put("lib/" + game.abi + "/" + GameFiles.LIBRARY, library);
        byte[] vulkan = vulkanLayer(library);
        if (vulkan != null) {
          files.put("lib/" + game.abi + "/" + GameFiles.VULKAN_LIBRARY, vulkan);
        }
      }
      File target = new File(folder, i == 0 ? "base.apk" : "split_" + i + ".apk");
      try (ZipEditor zip = new ZipEditor(apk)) {
        zip.write(target, files);
      }
      progress.at((int) (100 * (done + apk.length() / 2) / total));
      ApkSignature.sign(target, key, certificate);
      done += apk.length();
      progress.at((int) (100 * done / total));
      out.add(target);
    }
    return out;
  }

  /** The Vulkan layer that the library carries: a marker, a zero, the size in four bytes, the file. Null in a library from before 0.7.8. */
  static byte[] vulkanLayer(byte[] library) {
    byte[] marker = "REMIXPLUS-VULKAN-LAYER:\0".getBytes(StandardCharsets.US_ASCII);
    int end = library.length - marker.length - 8;
    for (int i = 0; i < end; i++) {
      int k = 0;
      while (k < marker.length && library[i + k] == marker[k]) {
        k++;
      }
      if (k == marker.length) {
        int from = i + k + 4;
        int size = ByteBuffer.wrap(library, i + k, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
        if (size > 0 && size <= library.length - from && library[from] == 0x7f && library[from + 1] == 'E') {
          return Arrays.copyOfRange(library, from, from + size);
        }
      }
    }
    return null;
  }

  private static boolean has(File apk, String name) throws IOException {
    try (ZipFile zip = new ZipFile(apk)) {
      return zip.getEntry(name) != null;
    }
  }

  static byte[] readFile(File apk, String name) throws IOException {
    try (ZipFile zip = new ZipFile(apk)) {
      ZipEntry e = zip.getEntry(name);
      if (e == null) {
        throw new IOException(apk.getName() + " has no " + name);
      }
      return readAll(zip.getInputStream(e));
    }
  }

  static byte[] readAll(InputStream in) throws IOException {
    try (InputStream i = in) {
      ByteArrayOutputStream o = new ByteArrayOutputStream();
      byte[] b = new byte[1 << 16];
      for (int n; (n = i.read(b)) > 0;) {
        o.write(b, 0, n);
      }
      return o.toByteArray();
    }
  }
}
