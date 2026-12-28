package remixplus.mobile.app;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Adds the flag that lets Android load a graphics layer into an app, com.android.graphics.injectLayers.enable, to a compiled AndroidManifest.xml.
 * Nothing else in the manifest changes, unless the game is to be installed as a second copy with an ID of its own.
 */
public final class ManifestEditor {
  static final String FLAG = "com.android.graphics.injectLayers.enable";
  private static final int STRINGS = 0x0001, RESOURCE_MAP = 0x0180, START = 0x0102, END = 0x0103, NAMESPACE_START = 0x0100, NAMESPACE_END = 0x0101, TEXT = 0x0104;
  private static final int ATTR_NAME = 0x01010003, ATTR_HAS_CODE = 0x0101000c, ATTR_EXPORTED = 0x01010010, ATTR_AUTHORITIES = 0x01010018, ATTR_VALUE = 0x01010024, TYPE_STRING = 3, TYPE_BOOLEAN = 0x12;
  private static final String ANDROID = "http://schemas.android.com/apk/res/android";

  private final List<String> strings = new ArrayList<>();
  private final List<Integer> resources = new ArrayList<>();
  private final List<byte[]> nodes = new ArrayList<>();

  private ManifestEditor() { }

  /** The starter is the name of a ContentProvider that comes with the wrapper, or null. */
  public static byte[] allowLayers(byte[] manifest, String starter) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    m.addFlag();
    m.addProvider(starter);
    return m.write();
  }

  /** Gives the app another ID. Split APKs need the same change, without the flag and the starter. */
  public static byte[] rename(byte[] manifest, AppRenamer to, boolean allowLayers, String starter) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    m.rename(to);
    if (allowLayers) {
      m.addFlag();
      m.addProvider(starter);
    }
    return m.write();
  }

  /** Android loads no Java classes at all for an app that says it has none. */
  public static boolean hasCode(byte[] manifest) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    ByteBuffer b = wrap(m.nodes.get(m.insideApplication() - 1));
    int first = 16 + (b.getShort(24) & 0xffff);
    for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
      int a = first + k * (b.getShort(26) & 0xffff);
      int name = b.getInt(a + 4);
      if (name < m.resources.size() && m.resources.get(name) == ATTR_HAS_CODE) {
        return b.getInt(a + 16) != 0;
      }
    }
    return true;
  }

  private interface Attributes {
    /** Returns the new text, or null to leave it. */
    String change(String element, String name, String value, boolean text) throws IOException;
  }

  private void attributes(Attributes fn) throws IOException {
    for (byte[] n : nodes) {
      ByteBuffer b = wrap(n);
      if (b.getShort(0) != START) {
        continue;
      }
      String element = strings.get(b.getInt(20));
      int first = 16 + (b.getShort(24) & 0xffff);
      for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
        int a = first + k * (b.getShort(26) & 0xffff);
        boolean text = (b.get(a + 15) & 0xff) == TYPE_STRING;
        String s = fn.change(element, strings.get(b.getInt(a + 4)), text ? strings.get(b.getInt(a + 16)) : null, text);
        if (s != null) {
          int i = text(s);
          b.putInt(a + 8, i).putShort(a + 12, (short) 8).put(a + 14, (byte) 0).put(a + 15, (byte) TYPE_STRING).putInt(a + 16, i);
        }
      }
    }
  }

  private static String swap(String value, String from, String to) {
    return value.equals(from) || value.startsWith(from + ".") || value.startsWith(from + ":") ? to + value.substring(from.length()) : null;
  }

  private void rename(final AppRenamer to) throws IOException {
    final String[] old = new String[1];
    final Set<String> declared = new HashSet<>();
    attributes(new Attributes() {
      @Override public String change(String element, String name, String value, boolean text) {
        if (element.equals("manifest") && name.equals("package")) {
          old[0] = value;
        }
        if (name.equals("name") && text && (element.equals("permission") || element.equals("permission-group") || element.equals("permission-tree"))) {
          declared.add(value);
        }
        return null;
      }
    });
    final String from = old[0];
    if (from == null) {
      throw new IOException("the manifest names no app");
    }
    final String mark = AppRenamer.SUFFIX;
    attributes(new Attributes() {
      @Override public String change(String element, String name, String value, boolean text) throws IOException {
        if (name.equals("authorities") && element.equals("provider") && !text) {
          throw new IOException("This game cannot be installed next to the original, because a name in it is not written out.");
        }
        if (name.equals("label") && element.equals("application")) {
          return to.label;
        }
        if (!text) {
          return null;
        }
        if (element.equals("manifest")) {
          return name.equals("package") ? to.newPackage : name.equals("sharedUserId") ? value + mark : null;
        }
        // Names of classes can leave out the app's ID, which is about to change.
        boolean component = element.equals("activity") || element.equals("activity-alias") || element.equals("service") || element.equals("receiver") || element.equals("provider") || element.equals("application") || element.equals("instrumentation");
        if (component && (name.equals("name") || name.equals("targetActivity") || name.equals("parentActivityName") || name.equals("backupAgent") || name.equals("manageSpaceActivity") || name.equals("appComponentFactory") || name.equals("zygotePreloadName"))) {
          return value.startsWith(".") ? from + value : value.indexOf('.') < 0 && !value.isEmpty() ? from + "." + value : null;
        }
        if (name.equals("process") || name.equals("taskAffinity") || name.equals("targetPackage")) {
          return swap(value, from, to.newPackage);
        }
        if (name.equals("authorities")) { // two apps cannot have the same one
          StringBuilder all = new StringBuilder();
          for (String one : value.split(";")) {
            String changed = swap(one, from, to.newPackage);
            all.append(all.length() == 0 ? "" : ";").append(changed == null ? one + mark : changed);
          }
          return all.toString();
        }
        // Nor can two apps define the same permission.
        if (declared.contains(value) && (name.toLowerCase(java.util.Locale.ROOT).endsWith("permission") || name.equals("permissionGroup") || (name.equals("name") && (element.startsWith("permission") || element.startsWith("uses-permission"))))) {
          String changed = swap(value, from, to.newPackage);
          return changed == null ? value + mark : changed;
        }
        return null;
      }
    });
  }

  /** The package that the manifest names. */
  public static String packageName(byte[] manifest) throws IOException {
    return rootAttribute(manifest, "package");
  }

  /** The name of a split, or null for a base APK. */
  public static String splitName(byte[] manifest) throws IOException {
    return rootAttribute(manifest, "split");
  }

  private static String rootAttribute(byte[] manifest, String name) throws IOException {
    ManifestEditor m = new ManifestEditor();
    m.read(manifest);
    for (byte[] n : m.nodes) {
      ByteBuffer b = wrap(n);
      if (b.getShort(0) != START || !"manifest".equals(m.strings.get(b.getInt(20)))) {
        continue;
      }
      int first = 16 + (b.getShort(24) & 0xffff);
      for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
        int a = first + k * (b.getShort(26) & 0xffff);
        if (name.equals(m.strings.get(b.getInt(a + 4))) && b.getInt(a + 8) >= 0) {
          return m.strings.get(b.getInt(a + 8));
        }
      }
      return null;
    }
    throw new IOException("the manifest names no app");
  }

  private static ByteBuffer wrap(byte[] b) {
    return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
  }

  private void read(byte[] data) throws IOException {
    ByteBuffer b = wrap(data);
    if (data.length < 8 || b.getShort(0) != 0x0003) {
      throw new IOException("not a compiled manifest");
    }
    for (int at = b.getShort(2); at + 8 <= data.length;) {
      int type = b.getShort(at) & 0xffff;
      int size = b.getInt(at + 4);
      if (size < 8 || at + size > data.length) {
        throw new IOException("damaged manifest");
      }
      if (type == STRINGS) {
        readStrings(b, at);
      } else if (type == RESOURCE_MAP) {
        for (int i = at + 8; i < at + size; i += 4) {
          resources.add(b.getInt(i));
        }
      } else {
        byte[] node = new byte[size];
        System.arraycopy(data, at, node, 0, size);
        nodes.add(node);
      }
      at += size;
    }
  }

  private void readStrings(ByteBuffer b, int at) {
    int header = b.getShort(at + 2) & 0xffff;
    int count = b.getInt(at + 8);
    boolean utf8 = (b.getInt(at + 16) & 0x100) != 0;
    int start = at + b.getInt(at + 20);
    for (int i = 0; i < count; i++) {
      int p = start + b.getInt(at + header + i * 4);
      if (utf8) {
        p += (b.get(p) & 0x80) != 0 ? 2 : 1;
        int n = b.get(p++) & 0xff;
        if ((n & 0x80) != 0) {
          n = (n & 0x7f) << 8 | (b.get(p++) & 0xff);
        }
        strings.add(new String(b.array(), p, n, StandardCharsets.UTF_8));
      } else {
        int n = b.getShort(p) & 0xffff;
        p += 2;
        if ((n & 0x8000) != 0) {
          n = (n & 0x7fff) << 16 | (b.getShort(p) & 0xffff);
          p += 2;
        }
        strings.add(new String(b.array(), p, n * 2, StandardCharsets.UTF_16LE));
      }
    }
  }

  private int text(String s) {
    int i = strings.indexOf(s);
    // The first strings are attribute names with a resource id. A plain string must not reuse one of those slots by accident.
    if (i >= 0) {
      return i;
    }
    strings.add(s);
    return strings.size() - 1;
  }

  /** Attribute names with a resource id have to stay in front of all other strings, so a missing one moves the rest up by one. */
  private int attribute(int resource, String name) {
    int i = resources.indexOf(resource);
    if (i >= 0) {
      return i;
    }
    int at = resources.size();
    resources.add(resource);
    strings.add(at, name);
    for (byte[] n : nodes) {
      shift(n, at);
    }
    return at;
  }

  private static void shift(byte[] node, int from) {
    ByteBuffer b = wrap(node);
    int type = b.getShort(0) & 0xffff;
    bump(b, 12, from);                                    // comment
    if (type == NAMESPACE_START || type == NAMESPACE_END || type == START || type == END) {
      bump(b, 16, from);
      bump(b, 20, from);
    } else if (type == TEXT) {
      bump(b, 16, from);
      if ((b.get(23) & 0xff) == TYPE_STRING) {
        bump(b, 24, from);
      }
    }
    if (type == START) {
      int first = 16 + (b.getShort(24) & 0xffff);
      int size = b.getShort(26) & 0xffff;
      int count = b.getShort(28) & 0xffff;
      for (int i = 0; i < count; i++) {
        int a = first + i * size;
        bump(b, a, from);
        bump(b, a + 4, from);
        bump(b, a + 8, from);
        if ((b.get(a + 15) & 0xff) == TYPE_STRING) {
          bump(b, a + 16, from);
        }
      }
    }
  }

  private static void bump(ByteBuffer b, int at, int from) {
    int v = b.getInt(at);
    if (v >= from) {                                      // -1 means none
      b.putInt(at, v + 1);
    }
  }

  private void addFlag() throws IOException {
    int name = attribute(ATTR_NAME, "name");
    int value = attribute(ATTR_VALUE, "value");
    int android = text(ANDROID);
    int element = text("meta-data");
    int flag = text(FLAG);
    int at = insideApplication();
    removeOld(name, flag);
    int line = wrap(nodes.get(at - 1)).getInt(8);

    ByteBuffer start = ByteBuffer.allocate(36 + 2 * 20).order(ByteOrder.LITTLE_ENDIAN);
    start.putShort((short) START).putShort((short) 16).putInt(start.capacity()).putInt(line).putInt(-1);
    start.putInt(-1).putInt(element).putShort((short) 20).putShort((short) 20).putShort((short) 2).putShort((short) 0).putShort((short) 0).putShort((short) 0);
    start.putInt(android).putInt(name).putInt(flag).putShort((short) 8).put((byte) 0).put((byte) TYPE_STRING).putInt(flag);
    start.putInt(android).putInt(value).putInt(-1).putShort((short) 8).put((byte) 0).put((byte) TYPE_BOOLEAN).putInt(-1);
    ByteBuffer end = ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN);
    end.putShort((short) END).putShort((short) 16).putInt(24).putInt(line).putInt(-1).putInt(-1).putInt(element);
    nodes.add(at, start.array());
    nodes.add(at + 1, end.array());
  }

  /** The place after the start of the application element. */
  private int insideApplication() throws IOException {
    for (int i = 0; i < nodes.size(); i++) {
      ByteBuffer b = wrap(nodes.get(i));
      if (b.getShort(0) == START && "application".equals(strings.get(b.getInt(20)))) {
        return i + 1;
      }
    }
    throw new IOException("the manifest has no application");
  }

  private void addProvider(String className) throws IOException {
    if (className == null) {
      return;
    }
    final String[] app = new String[1];
    attributes(new Attributes() {
      @Override public String change(String element, String name, String value, boolean text) {
        if (element.equals("manifest") && name.equals("package")) {
          app[0] = value;
        }
        return null;
      }
    });
    // Android finds attributes faster in the order of their resource ids, and relies on it.
    int name = attribute(ATTR_NAME, "name");
    int exported = attribute(ATTR_EXPORTED, "exported");
    int authorities = attribute(ATTR_AUTHORITIES, "authorities");
    int android = text(ANDROID);
    int element = text("provider");
    int type = text(className);
    int authority = text(app[0] + ".remixplus.start");
    int at = insideApplication();
    int line = wrap(nodes.get(at - 1)).getInt(8);

    ByteBuffer start = ByteBuffer.allocate(36 + 3 * 20).order(ByteOrder.LITTLE_ENDIAN);
    start.putShort((short) START).putShort((short) 16).putInt(start.capacity()).putInt(line).putInt(-1);
    start.putInt(-1).putInt(element).putShort((short) 20).putShort((short) 20).putShort((short) 3).putShort((short) 0).putShort((short) 0).putShort((short) 0);
    start.putInt(android).putInt(name).putInt(type).putShort((short) 8).put((byte) 0).put((byte) TYPE_STRING).putInt(type);
    start.putInt(android).putInt(exported).putInt(-1).putShort((short) 8).put((byte) 0).put((byte) TYPE_BOOLEAN).putInt(0);
    start.putInt(android).putInt(authorities).putInt(authority).putShort((short) 8).put((byte) 0).put((byte) TYPE_STRING).putInt(authority);
    ByteBuffer end = ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN);
    end.putShort((short) END).putShort((short) 16).putInt(24).putInt(line).putInt(-1).putInt(-1).putInt(element);
    nodes.add(at, start.array());
    nodes.add(at + 1, end.array());
  }

  /** Drops an existing flag, which may say false. */
  private void removeOld(int name, int flag) {
    for (int i = 0; i < nodes.size(); i++) {
      ByteBuffer b = wrap(nodes.get(i));
      if (b.getShort(0) != START || !"meta-data".equals(strings.get(b.getInt(20)))) {
        continue;
      }
      int first = 16 + (b.getShort(24) & 0xffff);
      for (int k = 0; k < (b.getShort(28) & 0xffff); k++) {
        int a = first + k * (b.getShort(26) & 0xffff);
        if (b.getInt(a + 4) == name && b.getInt(a + 8) == flag) {
          nodes.remove(i);
          nodes.remove(i);
          i--;
          break;
        }
      }
    }
  }

  private byte[] write() throws IOException {
    ByteArrayOutputStream text = new ByteArrayOutputStream();
    ByteBuffer offsets = ByteBuffer.allocate(strings.size() * 4).order(ByteOrder.LITTLE_ENDIAN);
    for (String s : strings) {
      offsets.putInt(text.size());
      int n = s.length();
      ByteBuffer head = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN);
      if (n > 0x7fff) {
        head.putShort((short) (0x8000 | n >> 16));
      }
      head.putShort((short) n);
      text.write(head.array(), 0, head.position());
      text.write(s.getBytes(StandardCharsets.UTF_16LE));
      text.write(new byte[2]);
    }
    while (text.size() % 4 != 0) {
      text.write(0);
    }
    int stringSize = 28 + offsets.capacity() + text.size();
    int mapSize = 8 + resources.size() * 4;
    int total = 8 + stringSize + mapSize;
    for (byte[] n : nodes) {
      total += n.length;
    }
    ByteBuffer out = ByteBuffer.allocate(total).order(ByteOrder.LITTLE_ENDIAN);
    out.putShort((short) 0x0003).putShort((short) 8).putInt(total);
    out.putShort((short) STRINGS).putShort((short) 28).putInt(stringSize).putInt(strings.size()).putInt(0).putInt(0).putInt(28 + offsets.capacity()).putInt(0);
    out.put(offsets.array()).put(text.toByteArray());
    out.putShort((short) RESOURCE_MAP).putShort((short) 8).putInt(mapSize);
    for (int r : resources) {
      out.putInt(r);
    }
    for (byte[] n : nodes) {
      out.put(n);
    }
    return out.array();
  }
}
