package remixplus.mobile.app;

import java.io.*;
import java.nio.file.Files;
import java.security.*;
import java.security.cert.X509Certificate;
import java.util.*;
import java.util.zip.*;


/** Gives an app another package name. usage: Rename IN.apk OUT.apk KEYSTORE PASSWORD PACKAGE NAME */
public class Rename {
  static byte[] read(ZipFile z, String n) throws IOException { return z.getInputStream(z.getEntry(n)).readAllBytes(); }
  public static void main(String[] a) throws Exception {
    KeyStore ks = KeyStore.getInstance("PKCS12"); ks.load(new FileInputStream(a[2]), a[3].toCharArray()); String alias = ks.aliases().nextElement();
    AppRenamer to = new AppRenamer(a[4], a[5]); Map<String, byte[]> files = new HashMap<>();
    try (ZipFile z = new ZipFile(a[0])) {
      byte[] m = read(z, "AndroidManifest.xml"); files.put("AndroidManifest.xml", ManifestEditor.rename(m, to, true));
      files.put("resources.arsc", AppRenamer.resources(read(z, "resources.arsc"), ManifestEditor.packageName(m), to.newPackage));
    }
    try (ZipEditor z = new ZipEditor(new File(a[0]))) { z.write(new File(a[1]), files); }
    ApkSignature.sign(new File(a[1]), (PrivateKey) ks.getKey(alias, a[3].toCharArray()), (X509Certificate) ks.getCertificate(alias));
  }
}
