package remixplus.mobile.app;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;

/** What it takes to install a second copy of a game next to the first: its new ID and the name under its icon. */
public final class AppRenamer {
  /** Copies are told from other apps by the end of their ID. */
  public static final String SUFFIX = ".remixplus";

  public final String newPackage;
  public final String label;

  public AppRenamer(String newPackage, String label) {
    this.newPackage = newPackage;
    this.label = label;
  }

  static boolean isCopy(String packageName) {
    return packageName.endsWith(SUFFIX);
  }

  static String original(String packageName) {
    return isCopy(packageName) ? packageName.substring(0, packageName.length() - SUFFIX.length()) : packageName;
  }

  /** Games look up their own pictures and texts by the app's ID, so the table of resources has to carry the new one too. Changes it in place. */
  static byte[] resources(byte[] table, String from, String to) {
    ByteBuffer b = ByteBuffer.wrap(table).order(ByteOrder.LITTLE_ENDIAN);
    if (table.length < 12 || b.getShort(0) != 0x0002 || to.length() > 127) {
      return table;
    }
    for (int at = b.getShort(2) & 0xffff; at + 8 <= table.length;) {
      int size = b.getInt(at + 4);
      if (size < 8 || size > table.length - at) {
        break;
      }
      if ((b.getShort(at) & 0xffff) == 0x0200 && size >= 268) {
        int n = 0;
        while (n < 128 && b.getShort(at + 12 + n * 2) != 0) {
          n++;
        }
        if (new String(table, at + 12, n * 2, StandardCharsets.UTF_16LE).equals(from)) {
          byte[] name = new byte[256];
          byte[] text = to.getBytes(StandardCharsets.UTF_16LE);
          System.arraycopy(text, 0, name, 0, text.length);
          System.arraycopy(name, 0, table, at + 12, 256);
        }
      }
      at += size;
    }
    return table;
  }
}
