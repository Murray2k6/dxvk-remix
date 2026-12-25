package remixplus.mobile.app;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.URL;
import java.net.URLConnection;
import java.security.MessageDigest;

/**
 * Newer builds of this app. GitHub publishes one after every build that passed all checks.
 * Android itself only accepts an update that is signed with the same key as this app.
 */
final class Updates {
  static String address = "https://github.com/Murray2k6/dxvk-remix/releases/download/mobile-latest/";

  private Updates() { }

  /** The newest build, or null when this one is as new. */
  static JSONObject newer(long installed) throws IOException, JSONException {
    ByteArrayOutputStream text = new ByteArrayOutputStream();
    try (InputStream in = open("version.json")) {
      byte[] b = new byte[4096];
      for (int n; (n = in.read(b)) > 0;) {
        text.write(b, 0, n);
        if (text.size() > 1 << 16) {
          throw new IOException("The answer is not a version.");
        }
      }
    }
    JSONObject v = new JSONObject(text.toString("UTF-8"));
    return v.getLong("versionCode") > installed ? v : null;
  }

  static void download(JSONObject version, File to, Patcher.Progress progress) throws Exception {
    MessageDigest sha = MessageDigest.getInstance("SHA-256");
    long size = Math.max(1, version.optLong("size", 1)), done = 0;
    try (InputStream in = open("RemixPlusMobile.apk"); FileOutputStream out = new FileOutputStream(to)) {
      byte[] b = new byte[1 << 16];
      for (int n; (n = in.read(b)) > 0;) {
        out.write(b, 0, n);
        sha.update(b, 0, n);
        done += n;
        progress.at((int) Math.min(100, done * 100 / size));
      }
    }
    StringBuilder hex = new StringBuilder();
    for (byte b : sha.digest()) {
      hex.append(String.format("%02x", b));
    }
    if (!hex.toString().equalsIgnoreCase(version.getString("sha256"))) {
      throw new IOException("The download is damaged. Try again later.");
    }
  }

  private static InputStream open(String name) throws IOException {
    URLConnection c = new URL(address + name).openConnection();
    c.setConnectTimeout(10000);
    c.setReadTimeout(20000);
    c.setUseCaches(false);
    return c.getInputStream();
  }
}
