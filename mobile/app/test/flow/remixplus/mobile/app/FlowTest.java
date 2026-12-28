package remixplus.mobile.app;

import android.content.Context;
import android.content.pm.*;
import android.os.Handler;
import android.provider.Settings;
import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.TimeUnit;
import org.json.*;

/** Installs, fails, restores and plays, with an Android that refuses what the real one refuses. */
public class FlowTest {
  static int failures;
  static App app;
  static MainActivity screen = new MainActivity();
  static final PackageManager pm = PackageManager.ONE;

  static void check(boolean ok, String what) { System.out.println((ok ? "ok      " : "FAILED  ") + what); if (!ok) { failures++; } }

  /** Runs the main thread until nothing happens any more. */
  static void settle() throws Exception {
    for (int quiet = 0; quiet < 3;) {
      Runnable r = Handler.queue.poll(250, TimeUnit.MILLISECONDS);
      if (r != null) { r.run(); quiet = 0; } else if (state().getString("busy").isEmpty() && !state().getBoolean("scanning")) { quiet++; }
    }
  }
  static JSONObject state() throws Exception { return new JSONObject(app.state()); }
  static JSONObject game(String p) throws Exception { JSONArray g = state().getJSONArray("games"); for (int i = 0; i < g.length(); i++) { if (g.getJSONObject(i).getString("package").equals(p)) { return g.getJSONObject(i); } } return null; }
  static String status(String p) throws Exception { JSONObject g = game(p); return g == null ? "none" : g.getString("status"); }
  static String opened() { return screen.opened.isEmpty() ? "" : screen.opened.get(screen.opened.size() - 1).action; }
  static boolean same(File a, File b) throws IOException { return Arrays.equals(Files.readAllBytes(a.toPath()), Files.readAllBytes(b.toPath())); }

  public static void main(String[] a) throws Exception {
    File t = new File(a[0]);
    Context.files = new File(t, "files"); Context.files.mkdirs(); Keys.file = new File(t, "k.p12");
    PatcherSamples.zip(new File(Context.files, "self.apk"), "lib/arm64-v8a/libRemixPlusMobile.so=arm64 library", "lib/armeabi-v7a/libRemixPlusMobile.so=arm library", "assets/starter.dex=starter");
    File base = new File(t, "base.apk"), split = new File(t, "split.apk");
    pm.put("com.maze", "Maze", 0, 0, base, split);
    pm.put("com.arena", "Arena", 0, 0, PatcherSamples.zip(new File(t, "f1.zip"), "lib/arm64-v8a/libunity.so", "lib/arm64-v8a/libtersafe2.so"));
    pm.put("com.mail", "Mail", 0, 4, PatcherSamples.zip(new File(t, "f2.zip"), "classes.dex"));
    pm.put("com.untagged", "Untagged", 0, -1, PatcherSamples.zip(new File(t, "f3.zip"), "lib/arm64-v8a/libgodot_android.so"));
    pm.put("com.valvesoftware.steamlink", "Steam Link", 0, 0, PatcherSamples.zip(new File(t, "f4.zip"), "lib/arm64-v8a/libSDL2.so"));
    pm.put("com.winpc", "PC games", 0, 0, PatcherSamples.zip(new File(t, "f5.zip"), "assets/box64/box64-0.3.7.tzst"));
    pm.put("com.textbox", "Text", 0, 0, PatcherSamples.zip(new File(t, "f6.zip"), "assets/ui/box64.png", "assets/ui/textbox64.dat", "lib/arm64-v8a/libgdx.so"));
    pm.put("com.gone", "Unreadable", 0, 0, new File(t, "nothing.apk"));
    pm.put("com.android.game", "Preloaded", ApplicationInfo.FLAG_SYSTEM, 0, base);
    File site = new File(t, "site"); site.mkdirs(); Updates.address = site.toURI().toString(); byte[] apk = Files.readAllBytes(base.toPath()); Files.write(new File(site, "RemixPlusMobile.apk").toPath(), apk);
    StringBuilder sum = new StringBuilder(); for (byte b : java.security.MessageDigest.getInstance("SHA-256").digest(apk)) { sum.append(String.format("%02x", b)); }
    String version = "{\"versionCode\":9,\"versionName\":\"0.9\",\"size\":" + apk.length + ",\"sha256\":\"" + sum + "\"}"; Files.write(new File(site, "version.json").toPath(), version.getBytes("UTF-8"));
    pm.put("remixplus.mobile.app", "Remix Plus Mobile", 0, 4, PatcherSamples.zip(new File(t, "own.zip"), "classes.dex")); pm.all.get("remixplus.mobile.app").versionCode = 4;
    android.os.Environment.shared = new File(t, "shared"); File obb = new File(t, "shared/Android/obb"); obb.mkdirs();
    app = App.get(new Context()); app.show(screen); app.resumed(); settle();
    check(status("com.maze").equals("ready") && status("com.untagged").equals("ready"), "finds games, also one that does not say it is a game");
    check(status("com.mail").equals("none") && status("com.android.game").equals("none"), "leaves other apps and system apps out");
    check(status("com.winpc").equals("unsupported") && status("com.textbox").equals("ready"), "knows an app that runs PC games from one with a file called box64.png");
    check(status("com.arena").equals("blocked") && status("com.gone").equals("unsupported"), "blocks anti-cheat and anything it cannot read");

    check(Updates.newer(9) == null && Updates.newer(4) != null && state().getString("newer").equals("0.9"), "finds a newer build, and none when it has the newest");
    app.updateApp(); settle(); check(pm.installer.last != null && pm.installer.last.name.equals("remixplus.mobile.app") && Arrays.equals(pm.installer.last.files.get("base.apk").toByteArray(), apk) && state().isNull("task"), "downloads the build and hands it to Android");
    Files.write(new File(site, "RemixPlusMobile.apk").toPath(), new byte[] { 1, 2, 3 }); pm.installer.last = null; app.updateApp(); settle(); check(pm.installer.last == null && state().getString("message").contains("damaged"), "a damaged download is not installed"); app.cancel();

    app.install("com.maze"); settle();
    check(state().isNull("task") && opened().isEmpty() && state().getString("message").contains("cannot run Remix Plus") && !new File(app(), "originals/com.maze").exists(), "changes nothing on a phone that cannot ray trace");
    app.devices(); check(opened().equals("android.intent.action.VIEW"), "opens the list of devices");
    screen.opened.clear(); Phone.graphics()[1] = "";

    app.install("com.arena"); settle();
    check(state().isNull("task") && opened().isEmpty() && state().getString("message").contains("anti-cheat"), "refuses a blocked game even when asked directly: " + state().getString("message"));

    app.install("com.valvesoftware.steamlink"); settle();
    check(status("com.valvesoftware.steamlink").equals("unsupported") && state().isNull("task") && state().getString("message").contains("streams"), "does not offer or change a streaming app");

    app.install("com.maze"); settle();
    check(opened().equals("uninstall") && pm.all.containsKey("com.maze") && new File(app(), "originals/com.maze/split_1.apk").isFile(), "keeps the original before it asks to uninstall");
    app.uninstallAnswered(); settle();
    check(pm.all.containsKey("com.maze") && !state().isNull("task"), "saying no to the uninstall changes nothing");
    app.cancel(); check(state().isNull("task") && !new File(app(), "originals/com.maze").exists() && !new File(app(), "patched/com.maze").exists(), "cancel cleans up");

    app.install("com.maze"); settle(); pm.all.remove("com.maze"); app.uninstallAnswered(); settle();
    PackageInstaller.Session s = pm.installer.last; s.ask(); settle();
    check(opened().equals("confirm") && s.files.size() == 2 && (s.answer.flags & 0x02000000) != 0, "installs both APKs and passes Android's question on");
    pm.installer.failWith = "INSTALL_FAILED_INSUFFICIENT_STORAGE"; s.allow(null); settle();
    check(state().getJSONObject("task").getString("step").equals("install") && state().getString("message").contains("STORAGE") && new File(app(), "originals/com.maze/base.apk").isFile(), "after a failed install the task and the original are still there");
    pm.installer.failWith = null; app.original(); settle(); s = pm.installer.last; s.allow(new File(t, "i1")); settle();
    check(status("com.maze").equals("ready") && same(base, new File(t, "i1/base.apk")) && same(split, new File(t, "i1/split_1.apk")) && state().isNull("task"), "the original comes back byte for byte");

    app.install("com.maze"); settle(); pm.all.remove("com.maze"); app.uninstallAnswered(); settle(); pm.installer.last.allow(new File(t, "i2")); settle();
    check(status("com.maze").equals("installed") && game("com.maze").getBoolean("original") && !new File(app(), "patched/com.maze").exists(), "installed, original kept, patched copy deleted");
    app.play("com.maze", true); settle();
    check(!opened().startsWith("launch") && state().getString("message").contains("setup"), "does not start without the permission");
    Settings.allowed = true; app.play("com.maze", true); Thread.sleep(700); settle();
    check(opened().equals("launch com.maze") && "-force-gles".equals(screen.opened.get(screen.opened.size() - 1).extras.get("unity")) && "com.maze".equals(Settings.values.get("gpu_debug_app")) && "libRemixPlusMobile.so".equals(Settings.values.get("gpu_debug_layers_gles")) && "VK_LAYER_remixplus_mobile".equals(Settings.values.get("gpu_debug_layers")) && "1".equals(Settings.values.get("enable_gpu_debug_layers")), "starts with the wrapper turned on for this game");

    android.app.Activity door = new android.app.Activity(); Settings.values.put("gpu_debug_app", "com.other");
    app.startFromHome(door, "com.maze"); Thread.sleep(300); settle(); Thread.sleep(700); settle();
    check(door.finished && door.opened.size() == 1 && door.opened.get(0).action.equals("launch com.maze") && "com.maze".equals(Settings.values.get("gpu_debug_app")) && "-force-gles".equals(door.opened.get(0).extras.get("unity")) && door.opened.get(0).extras.get("remixplus.started") != null, "a start from the home screen switches the wrapper over to that game");
    Settings.allowed = false; door = new android.app.Activity(); app.startFromHome(door, "com.maze"); Thread.sleep(300); settle(); Thread.sleep(700); settle();
    check(door.finished && door.opened.size() == 1 && android.widget.Toast.shown.contains("setup"), "without the permission the game still starts, and says why it looks the same"); Settings.allowed = true;
    door = new android.app.Activity(); android.app.Activity none = new android.app.Activity(); app.startFromHome(door, "com.untagged"); app.startFromHome(none, null); Thread.sleep(300); settle(); Thread.sleep(700); settle();
    check(door.finished && door.opened.isEmpty() && none.finished && none.opened.isEmpty() && "com.maze".equals(Settings.values.get("gpu_debug_app")), "other apps cannot use it to start something that has no wrapper");

    android.content.Intent start = screen.opened.get(screen.opened.size() - 1).extras.get("remixplus.report") instanceof android.app.PendingIntent ? ((android.app.PendingIntent) screen.opened.get(screen.opened.size() - 1).extras.get("remixplus.report")).intent : null;
    check(start != null && game("com.maze").getString("report").isEmpty() && game("com.maze").getLong("played") > 0, "the game gets a way to report back");
    new ReportReceiver().onReceive(new Context(), start.putExtra("report", "traced\nframes: 9")); settle();
    check(game("com.maze").getString("report").startsWith("traced") && app.reportFor("com.maze").contains("Test Phone, Android 14") && app.reportFor("com.maze").contains("frames: 9"), "the report shows up with the game and can be copied");

    check(!game("com.maze").getBoolean("old"), "a copy with this app's wrapper is current");
    PatcherSamples.zip(new File(Context.files, "self.apk"), "assets/starter.dex=starter", "lib/arm64-v8a/libRemixPlusMobile.so=newer arm64 library", "lib/armeabi-v7a/libRemixPlusMobile.so=newer arm library");
    check(game("com.maze").getBoolean("old"), "an older wrapper is noticed");
    app.update("com.maze", "Maze"); settle(); s = pm.installer.last; int uninstalls = 0; for (android.content.Intent i : screen.opened) { uninstalls += "uninstall".equals(i.action) ? 1 : 0; }
    check(pm.all.containsKey("com.maze") && s.files.size() == 2 && !state().isNull("task"), "an update is installed over the game");
    app.resumed(); settle(); check(!state().isNull("task"), "an unanswered update stays open"); app.cancel(); check(state().isNull("task") && status("com.maze").equals("installed") && game("com.maze").getBoolean("original"), "cancelling an update keeps the game and the original");
    app.update("com.maze", "Maze"); settle(); pm.installer.last.allow(new File(t, "i4")); settle(); int after = 0; for (android.content.Intent i : screen.opened) { after += "uninstall".equals(i.action) ? 1 : 0; }
    check(status("com.maze").equals("installed") && !game("com.maze").getBoolean("old") && after == uninstalls && state().isNull("task") && new File(app(), "originals/com.maze/base.apk").isFile(), "updated without uninstalling: " + state().getString("message"));

    app.restore("com.maze", "Maze"); settle(); check(opened().equals("uninstall"), "restore asks to uninstall first");
    pm.all.remove("com.maze"); app.uninstallAnswered(); settle(); s = pm.installer.last;
    // The app was closed before Android answered, and the installation went through.
    s.answer = new android.app.PendingIntent(); s.answer.intent = new android.content.Intent("lost"); s.answer.intent.target = Lost.class; s.allow(new File(t, "i3")); app.resumed(); settle();
    check(status("com.maze").equals("ready") && state().isNull("task") && !new File(app(), "originals/com.maze").exists(), "finishes a restore whose answer was missed");

    // APKs that somebody picked.
    File maze = new File(t, "bundle.xapk");
    PatcherSamples.bundle(maze, "icon.png", null, "config.arm64_v8a.apk", split, "../../com.sample.game.apk", base);
    app.pick(); check(opened().equals("pick"), "asks for a file");
    app.picked(Arrays.asList(android.net.Uri.parse(maze.getPath()))); settle();
    JSONObject g = state().getJSONObject("picked");
    check(g.getString("package").equals("com.sample.game") && g.getString("status").equals("ready") && !g.getBoolean("installed"), "reads a bundle: " + state().getString("message"));
    app.installPicked(false); settle(); s = pm.installer.last;
    check(s.name.equals("com.sample.game") && s.files.size() == 2 && !opened().equals("uninstall") && state().isNull("picked") && !new File(app(), "picked").exists(), "a game that is not installed is installed right away");
    app.cancel(); check(state().isNull("task") && !new File(app(), "patched/com.sample.game").exists() && !new File(app(), "originals/com.sample.game").exists(), "cancel leaves nothing behind");
    app.picked(Arrays.asList(android.net.Uri.parse(split.getPath()), android.net.Uri.parse(base.getPath()))); settle(); app.installPicked(false); settle(); pm.installer.last.allow(new File(t, "i5")); settle();
    check(status("com.sample.game").equals("installed") && game("com.sample.game").getBoolean("original") && state().isNull("task"), "installed from an APK and its split");
    app.picked(Arrays.asList(android.net.Uri.parse(new File(t, "i5/base.apk").getPath()), android.net.Uri.parse(new File(t, "i5/split_1.apk").getPath()))); settle();
    check(state().getJSONObject("picked").getString("status").equals("unsupported"), "a file that already has Remix Plus is refused"); app.forgetPicked();
    app.picked(Arrays.asList(android.net.Uri.parse(maze.getPath()))); settle(); app.installPicked(false); settle(); pm.installer.last.allow(new File(t, "i6")); settle();
    check(status("com.sample.game").equals("installed") && state().isNull("task"), "a newer file goes over our own copy without uninstalling");
    pm.put("com.sample.game", "Sample", 0, 0, base, split); app.resumed(); settle();
    app.picked(Arrays.asList(android.net.Uri.parse(maze.getPath()))); settle(); check(state().getJSONObject("picked").getBoolean("installed"), "says when the game is installed");
    app.installPicked(false); settle(); check(opened().equals("uninstall") && pm.all.containsKey("com.sample.game"), "the store's copy is only replaced after asking"); app.cancel();
    app.picked(Arrays.asList(android.net.Uri.parse(new File(t, "pairip.apk").getPath()))); settle();
    check(state().getJSONObject("picked").getString("status").equals("blocked"), "the anti-cheat check covers files too");
    app.installPicked(false); settle(); check(state().isNull("task") && state().getString("message").contains("anti-cheat"), "and holds when asked directly"); app.forgetPicked();
    app.picked(Arrays.asList(android.net.Uri.parse(split.getPath()))); settle(); check(state().isNull("picked") && state().getString("message").contains("main APK"), "a split alone: " + state().getString("message"));
    app.picked(Arrays.asList(android.net.Uri.parse(new File(t, "k.p12").getPath()))); settle(); check(state().isNull("picked") && !state().getString("message").isEmpty() && !new File(app(), "picked").exists(), "not an APK at all: " + state().getString("message"));

    // A copy next to the original.
    File own = new File(obb, "com.maze"); own.mkdirs(); Files.write(new File(own, "main.7.com.maze.obb").toPath(), new byte[300000]); new File(own, "sub").mkdirs(); Files.write(new File(own, "sub/x").toPath(), new byte[] { 5 });
    screen.opened.clear(); app.installCopy("com.maze"); settle(); s = pm.installer.last;
    check(s.name.equals("com.maze.remixplus") && s.files.size() == 2 && !opened().equals("uninstall") && pm.all.containsKey("com.maze"), "a copy is installed without touching the original: " + state().getString("message"));
    app.cancel(); check(state().isNull("task") && !new File(app(), "patched/com.maze.remixplus").exists() && !new File(app(), "originals/com.maze.remixplus").exists(), "cancelling the copy leaves nothing behind");
    app.installCopy("com.maze"); settle(); pm.installer.last.allow(new File(t, "i7")); settle();
    check(status("com.maze").equals("ready") && status("com.maze.remixplus").equals("installed") && game("com.maze.remixplus").getBoolean("copy") && game("com.maze").getBoolean("hasCopy"), "both are there");
    File copied = new File(obb, "com.maze.remixplus/main.7.com.maze.remixplus.obb");
    check(copied.length() == 300000 && new File(obb, "com.maze.remixplus/sub/x").length() == 1 && new File(own, "main.7.com.maze.obb").length() == 300000 && !game("com.maze.remixplus").getBoolean("needsData"), "its data files are copied under the new name: " + state().getString("message"));
    PatcherSamples.zip(new File(Context.files, "self.apk"), "assets/starter.dex=starter", "lib/arm64-v8a/libRemixPlusMobile.so=newest arm64 library", "lib/armeabi-v7a/libRemixPlusMobile.so=newest arm library");
    app.update("com.maze.remixplus", "Maze Remix"); settle(); check(pm.installer.last.name.equals("com.maze.remixplus") && ManifestEditor.packageName(Patcher.readFile(new File(app(), "patched/com.maze.remixplus/base.apk"), "AndroidManifest.xml")).equals("com.maze.remixplus"), "an update keeps the copy's ID"); app.cancel(); check(new File(app(), "originals/com.maze.remixplus/base.apk").isFile(), "and the stored original");
    app.remove("com.maze", "Maze"); settle(); check(state().isNull("task"), "only copies can be removed this way");
    app.remove("com.maze.remixplus", "Maze Remix"); settle(); check(opened().equals("uninstall"), "removing the copy asks first"); app.uninstallAnswered(); settle(); check(!state().isNull("task"), "saying no keeps it"); app.cancel(); check(new File(app(), "originals/com.maze.remixplus/base.apk").isFile() && state().isNull("task"), "with everything it needs");
    app.remove("com.maze.remixplus", "Maze Remix"); settle(); pm.all.remove("com.maze.remixplus"); app.uninstallAnswered(); settle(); check(state().isNull("task") && !new File(app(), "originals/com.maze.remixplus").exists() && pm.all.containsKey("com.maze"), "the copy goes, the original stays");

    // An .xapk with data files.
    File big = new File(t, "main.obb"); Files.write(big.toPath(), new byte[200000]); File xapk = new File(t, "game.xapk"); pm.all.remove("com.sample.game");
    PatcherSamples.bundle(xapk, "manifest.json", null, "com.sample.game.apk", base, "config.arm64_v8a.apk", split, "Android/obb/com.sample.game/main.3.com.sample.game.obb", big, "Android/obb/com.sample.game/../../../evil.obb", big);
    app.picked(Arrays.asList(android.net.Uri.parse(xapk.getPath()))); settle(); app.installPicked(false); settle(); pm.installer.last.allow(new File(t, "i8")); settle();
    check(new File(obb, "com.sample.game/main.3.com.sample.game.obb").length() == 200000 && new File(obb, "com.sample.game/evil.obb").isFile() && !new File(app(), "obb/com.sample.game").exists() && !new File(app(), "picked").exists(), "the data files of an .xapk go to their place, and only there");

    Process p = new ProcessBuilder("sh", "-c", Phone.savesScript(new File(t, "data").getPath(), "com.sample.game", "com.sample.game.remixplus", 10200)).redirectErrorStream(true).start(); String said = new String(p.getInputStream().readAllBytes()); File saves = new File(t, "data/data/com.sample.game.remixplus");
    check(said.trim().equals("copied") && new File(saves, "shared_prefs/com.sample.game.remixplus.v2.playerprefs.xml").isFile() && new File(saves, "files/com.sample.game.remixplus dir/x com.sample.game.remixplus.dat").isFile() && !new File(saves, "files/old").exists() && !new File(saves, "cache").exists() && new File(t, "data/media/0/Android/data/com.sample.game.remixplus/files/level").isFile(), "saves are copied and renamed: " + said.trim());
    System.exit(failures);
  }

  static File app() { return Context.files; }
  public static final class Lost extends android.content.BroadcastReceiver { @Override public void onReceive(Context c, android.content.Intent i) { } }
}
