package remixplus.mobile.app;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.PendingIntent;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** The app's state, apart from the screen that shows it. Long work runs on one background thread. */
final class App {
  static final int UNINSTALL = 1;
  static final int PICK = 2;
  private static final String DEVICES = "https://github.com/Murray2k6/dxvk-remix/blob/feat/20261224-remix-plus-mobile/mobile/docs/Compatibility.md";
  private static App only;

  private final Context context;
  private final Games games;
  private final Installer installer;
  /** What the wrapper said in each game's last run, and when that run began. */
  private final SharedPreferences reports;
  private final ExecutorService work = Executors.newSingleThreadExecutor();
  private final Handler main = new Handler(Looper.getMainLooper());
  private final Map<String, JSONObject> found = new LinkedHashMap<>();
  private MainActivity screen;
  private boolean scanning;
  private String busy = "";
  private int percent = -1;
  private String message = "";
  private boolean messageIsError;
  private String[] graphics;
  /** The files somebody picked, copied into this app, and what they are. */
  private List<File> pickedFiles;
  private JSONObject picked;
  /** A newer build of this app, or null. */
  private JSONObject newer;
  private boolean askedForUpdates;

  static synchronized App get(Context c) {
    if (only == null) {
      only = new App(c.getApplicationContext());
    }
    return only;
  }

  private App(Context c) {
    context = c;
    games = new Games(c);
    installer = new Installer(c, games);
    reports = c.getSharedPreferences("reports", Context.MODE_PRIVATE);
  }

  void show(MainActivity a) {
    screen = a;
  }

  void hide(MainActivity a) {
    if (screen == a) {
      screen = null;
    }
  }

  /** The screen came to the front. An uninstall may have happened meanwhile. */
  void resumed() {
    reconcile();
    scan();
    lookForUpdates();
  }

  /** Once per start. Without a connection, nothing is said. */
  private void lookForUpdates() {
    if (askedForUpdates) {
      return;
    }
    askedForUpdates = true;
    new Thread(new Runnable() {
      @Override public void run() {
        try {
          JSONObject v = Updates.newer(games.info(context.getPackageName()).versionCode);
          synchronized (App.this) {
            newer = v;
          }
          changed();
        } catch (Exception e) {
          // Offline, or no build has been published yet.
        }
      }
    }).start();
  }

  void updateApp() {
    final JSONObject v = newer;
    if (v == null) {
      return;
    }
    run("Downloading Remix Plus Mobile " + v.optString("versionName"), new Work() {
      @Override public void run() throws Exception {
        String own = context.getPackageName();
        File folder = installer.patched(own);
        Installer.delete(folder);
        if (!folder.mkdirs()) {
          throw new IOException("Could not create a folder for the download.");
        }
        try {
          Updates.download(v, new File(folder, "base.apk"), new Patcher.Progress() {
            @Override public void at(int n) {
              busy("Downloading Remix Plus Mobile " + v.optString("versionName"), n);
            }
          });
          installer.install(new JSONObject().put("package", own).put("restore", false));
        } finally {
          Installer.delete(folder);
        }
      }
    });
  }

  /** Closes a task whose installation finished while this app was not running. */
  private void reconcile() {
    JSONObject t = installer.task();
    PackageInfo p = t == null || !t.optString("step").equals("install") ? null : games.info(t.optString("package"));
    if (p == null) {
      return;
    }
    try {
      GameFiles now = GameFiles.read(Games.apks(p.applicationInfo));
      if (t.optBoolean("update") ? now.hasWrapper && installer.isCurrent(now.wrapperCrc) : now.hasWrapper != t.optBoolean("restore")) {
        installer.finished(t);
      }
    } catch (IOException e) {
      say("The installed game could not be read: " + e.getMessage(), true);
    }
  }

  void scan() {
    synchronized (this) {
      if (scanning) {
        return;
      }
      scanning = true;
    }
    changed();
    work.execute(new Runnable() {
      @Override public void run() {
        find();
      }
    });
  }

  private void find() {
    if (graphics == null) {
      graphics = Phone.graphics();
      changed();
    }
    final Map<String, JSONObject> now = new LinkedHashMap<>();
    try {
      games.scan(new Games.Found() {
        @Override public void game(JSONObject g) {
          synchronized (App.this) {
            now.put(g.optString("package"), g);
            found.put(g.optString("package"), g);
          }
          changed();
        }
      });
    } catch (Exception e) {
      say("The list of games is not complete: " + e.getMessage(), true);
    }
    synchronized (this) {
      found.clear();
      found.putAll(now);
      scanning = false;
    }
    changed();
  }

  synchronized String state() {
    try {
      JSONObject s = new JSONObject();
      JSONArray list = new JSONArray();
      for (JSONObject g : found.values()) {
        String p = g.getString("package");
        g.put("original", installer.hasOriginal(p));
        if (g.getString("status").equals("installed")) {
          g.put("old", !installer.isCurrent(g.optLong("wrapper"))).put("report", reports.getString(p, "")).put("played", reports.getLong("played:" + p, 0));
          g.put("copy", AppRenamer.isCopy(p)).put("needsData", installer.needsData(p));
        }
        g.put("hasCopy", !AppRenamer.isCopy(p) && games.info(p + AppRenamer.SUFFIX) != null);
        list.put(g);
      }
      JSONArray kept = new JSONArray();
      File[] originals = new File(context.getFilesDir(), "originals").listFiles();
      JSONObject task = installer.task();
      if (originals != null) {
        for (File f : originals) {
          if (!found.containsKey(f.getName()) && (task == null || !f.getName().equals(task.optString("package"))) && games.info(f.getName()) == null) {
            kept.put(f.getName());
          }
        }
      }
      s.put("games", list).put("kept", kept).put("scanning", scanning).put("busy", busy).put("percent", percent).put("message", message).put("messageIsError", messageIsError).put("task", task == null ? JSONObject.NULL : task);
      s.put("gpu", graphics == null ? "" : graphics[0]).put("gpuLacks", graphics == null ? JSONObject.NULL : graphics[1]).put("software", graphics == null ? "" : graphics[2]);
      s.put("newer", newer == null ? "" : newer.optString("versionName"));
      s.put("picked", picked == null ? JSONObject.NULL : picked.put("installed", games.info(picked.getString("package")) != null));
      s.put("canTurnOn", Phone.canTurnOn(context)).put("canInstall", Phone.canInstall(context)).put("root", Phone.hasRoot()).put("reachesData", DataFiles.reachable());
      s.put("command", "adb shell pm grant " + context.getPackageName() + " " + Phone.PERMISSION);
      return s.toString();
    } catch (JSONException e) {
      return "{}";
    }
  }

  private void changed() {
    main.post(new Runnable() {
      @Override public void run() {
        if (screen != null) {
          screen.refresh();
        }
      }
    });
  }

  private void say(String text, boolean error) {
    synchronized (this) {
      message = text == null ? "" : text;
      messageIsError = error;
    }
    changed();
  }

  private void busy(String what, int n) {
    synchronized (this) {
      busy = what;
      percent = n;
    }
    changed();
  }

  private interface Work {
    void run() throws Exception;
  }

  private void run(String what, final Work w) {
    synchronized (this) {
      if (!busy.isEmpty()) {
        return;
      }
      busy = what;
      percent = -1;
      message = "";
    }
    changed();
    work.execute(new Runnable() {
      @Override public void run() {
        try {
          w.run();
        } catch (Exception e) {
          say(e.getMessage() == null ? e.toString() : e.getMessage(), true);
        }
        busy("", -1);
      }
    });
  }

  /** Installs a copy next to the original. */
  void installCopy(final String packageName) {
    if (installer.task() != null) {
      return;
    }
    run("Making a copy with Remix Plus", new Work() {
      @Override public void run() throws Exception {
        if (!Phone.graphics()[1].isEmpty()) {
          throw new IOException("This phone cannot run Remix Plus, so nothing was changed.");
        }
        installer.prepareCopy(packageName, new Patcher.Progress() {
          @Override public void at(int n) {
            busy("Making a copy with Remix Plus", n);
          }
        });
        nextSoon();
      }
    });
  }

  void remove(String packageName, String name) {
    if (installer.task() == null && AppRenamer.isCopy(packageName)) {
      try {
        installer.prepareRemove(packageName, name);
      } catch (JSONException e) {
        return;
      }
      next();
    }
  }

  /** Puts the game's data files where the installed game looks for them. */
  void copyData(final String packageName) {
    run("Copying the game's data files", new Work() {
      @Override public void run() throws Exception {
        if (!DataFiles.reachable()) {
          throw new IOException("Android opens the folder of the data files only after a restart of this app. Close it, open it again, and tap Copy data files.");
        }
        installer.copyData(packageName, new Patcher.Progress() {
          @Override public void at(int n) {
            busy("Copying the game's data files", n);
          }
        });
        say("The data files are in place.", false);
      }
    });
  }

  /** With root, a copy can also start with the original's saves and downloads. */
  void copySaves(final String packageName) {
    run("Copying the saves", new Work() {
      @Override public void run() throws Exception {
        PackageInfo to = games.info(packageName);
        String original = AppRenamer.original(packageName);
        if (to == null || !AppRenamer.isCopy(packageName) || games.info(original) == null) {
          throw new IOException("The original or the copy is no longer installed.");
        }
        say(Phone.copySavesWithRoot(original, packageName, to.applicationInfo.uid) ? "The copy has the original's saves now." : "The saves could not be copied. Root may have been refused.", false);
      }
    });
  }

  void install(final String packageName) {
    if (installer.task() != null) {
      return;
    }
    run("Making a copy with Remix Plus", new Work() {
      @Override public void run() throws Exception {
        if (!Phone.graphics()[1].isEmpty()) {
          throw new IOException("This phone cannot run Remix Plus, so nothing was changed.");
        }
        installer.prepare(packageName, new Patcher.Progress() {
          @Override public void at(int n) {
            busy("Making a copy with Remix Plus", n);
          }
        });
        nextSoon();
      }
    });
  }

  /** Asks for an APK, its splits, or a bundle of them. */
  void pick() {
    if (screen != null && installer.task() == null) {
      screen.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), PICK);
    }
  }

  void picked(final List<Uri> files) {
    if (files.isEmpty()) {
      return;
    }
    run("Reading the files", new Work() {
      @Override public void run() throws Exception {
        forgetPicked();
        File work = work();
        if (!work.mkdirs()) {
          throw new IOException("Could not create a folder for the files.");
        }
        try {
          List<File> copies = new ArrayList<>();
          for (Uri u : files) {
            File copy = new File(work, "picked_" + copies.size() + ".apk");
            try (InputStream in = context.getContentResolver().openInputStream(u); FileOutputStream out = new FileOutputStream(copy)) {
              if (in == null) {
                throw new IOException("This file cannot be opened.");
              }
              Installer.copy(in, out);
            }
            copies.add(copy);
          }
          List<File> apks = ApkFiles.collect(copies, work);
          JSONObject g = games.inspectFiles(apks);
          synchronized (App.this) {
            pickedFiles = apks;
            picked = g;
          }
        } catch (Exception e) {
          forgetPicked();
          throw e;
        }
      }
    });
  }

  private File work() {
    return new File(context.getFilesDir(), "picked");
  }

  void forgetPicked() {
    synchronized (this) {
      pickedFiles = null;
      picked = null;
    }
    Installer.delete(work());
    changed();
  }

  void installPicked(final boolean copy) {
    final List<File> files = pickedFiles;
    if (files == null || installer.task() != null) {
      return;
    }
    run("Making a copy with Remix Plus", new Work() {
      @Override public void run() throws Exception {
        if (!Phone.graphics()[1].isEmpty()) {
          throw new IOException("This phone cannot run Remix Plus, so nothing was changed.");
        }
        installer.prepareFiles(files, copy, new Patcher.Progress() {
          @Override public void at(int n) {
            busy("Making a copy with Remix Plus", n);
          }
        });
        forgetPicked();
        nextSoon();
      }
    });
  }

  void update(final String packageName, final String name) {
    if (installer.task() != null) {
      return;
    }
    run("Updating Remix Plus in " + name, new Work() {
      @Override public void run() throws Exception {
        installer.prepareUpdate(packageName, name, new Patcher.Progress() {
          @Override public void at(int n) {
            busy("Updating Remix Plus in " + name, n);
          }
        });
        nextSoon();
      }
    });
  }

  void restore(final String packageName, final String name) {
    if (installer.task() != null) {
      return;
    }
    run("Getting the original ready", new Work() {
      @Override public void run() throws Exception {
        installer.prepareRestore(packageName, name);
        nextSoon();
      }
    });
  }

  /** After the current work has ended, since only one thing runs at a time. */
  private void nextSoon() {
    main.postDelayed(new Runnable() {
      @Override public void run() {
        next();
      }
    }, 100);
  }

  /** Takes the waiting task one step further. */
  void next() {
    final JSONObject t = installer.task();
    if (t == null) {
      return;
    }
    String packageName = t.optString("package");
    if (t.optBoolean("remove") && games.info(packageName) == null) {
      installer.removed(t);
      say(t.optString("name") + " is uninstalled. The original was not touched.", false);
      scan();
      return;
    }
    if (games.info(packageName) != null && !t.optBoolean("update")) {
      if (screen != null) {
        screen.startActivityForResult(new Intent(Intent.ACTION_UNINSTALL_PACKAGE, Uri.parse("package:" + packageName)).putExtra(Intent.EXTRA_RETURN_RESULT, true), UNINSTALL);
      }
      return;
    }
    run("Installing " + t.optString("name"), new Work() {
      @Override public void run() throws Exception {
        installer.install(t.put("step", "install"));
      }
    });
  }

  void uninstallAnswered() {
    JSONObject t = installer.task();
    if (t == null) {
      return;
    }
    if (games.info(t.optString("package")) != null) {
      say("Nothing was changed. The game is still installed.", false);
      return;
    }
    if (!t.optBoolean("remove")) {
      try {
        installer.setTask(t.put("step", "install"));
      } catch (JSONException e) {
        return;
      }
    }
    next();
  }

  /** The installation failed after the game was removed. Puts the original back instead. */
  void original() {
    JSONObject t = installer.task();
    if (t != null) {
      try {
        installer.setTask(t.put("restore", true));
        next();
      } catch (JSONException e) {
        say(e.getMessage(), true);
      }
    }
  }

  void cancel() {
    installer.cancel();
    say("", false);
  }

  void forget(String packageName) {
    if (games.info(packageName) == null) {
      Installer.delete(installer.originals(packageName));
      changed();
    }
  }

  void confirm(Intent question) {
    if (screen != null && question != null) {
      screen.startActivity(question);
    } else {
      say("Android waits for your answer. Tap Continue.", false);
    }
  }

  void installed(boolean ok, String reason) {
    JSONObject t = installer.task();
    if (ok && t != null) {
      installer.finished(t);
      say(t.optBoolean("restore") ? t.optString("name") + " is the original again." : "Remix Plus is in " + t.optString("name") + ". Start it from here.", false);
      if (!t.optBoolean("restore") && installer.needsData(t.optString("package"))) {
        copyData(t.optString("package"));
      }
    } else if (!ok) {
      say("Android did not install it" + (reason == null ? "." : ": " + reason), true);
    }
    scan();
  }

  void grantWithRoot() {
    run("Asking for root", new Work() {
      @Override public void run() throws Exception {
        boolean granted = Phone.grantWithRoot(context);
        say(granted ? "" : "Root was not granted.", !granted);
      }
    });
  }

  void play(String packageName, boolean unity) {
    if (context.getPackageManager().getLaunchIntentForPackage(packageName) == null) {
      say("This game cannot be started from here.", true);
      return;
    }
    try {
      Phone.turnOnFor(context, packageName);
    } catch (SecurityException e) {
      say("Android did not allow turning the wrapper on. Do the setup step first.", true);
      return;
    }
    start(packageName, unity, screen);
  }

  /** A patched game was started from the home screen and has closed itself again. It has to come back in every case, if need be without the wrapper. */
  void startFromHome(final Activity from, final String packageName) {
    new Thread(new Runnable() {                           // reading a game for the first time takes a moment
      @Override public void run() {
        boolean ours = false;
        boolean unity = false;
        try {
          PackageInfo p = packageName == null ? null : games.info(packageName);
          JSONObject g = p == null ? null : games.read(p);
          ours = g != null && g.optString("status").equals("installed") && context.getPackageManager().getLaunchIntentForPackage(packageName) != null;
          unity = ours && g.optString("engine").equals("Unity");
        } catch (JSONException e) {
          // Not a game of this app.
        }
        final boolean known = ours;
        final boolean isUnity = unity;
        main.post(new Runnable() {
          @Override public void run() {
            if (!known) {
              from.finish();
              return;
            }
            try {
              Phone.turnOnFor(context, packageName);
            } catch (SecurityException e) {
              Toast.makeText(context, "Without Remix Plus: the setup step in Remix Plus Mobile is missing.", Toast.LENGTH_LONG).show();
            }
            start(packageName, isUnity, from);
          }
        });
      }
    }).start();
  }

  private void start(String packageName, boolean unity, final Activity from) {
    final Intent start = context.getPackageManager().getLaunchIntentForPackage(packageName);
    // A running copy would keep going without the wrapper, and new settings reach new processes a moment later.
    ((ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE)).killBackgroundProcesses(packageName);
    if (unity) {
      start.putExtra("unity", "-force-gles");
    }
    Intent report = new Intent("remixplus.mobile.app.REPORT").setClass(context, ReportReceiver.class).putExtra("package", packageName);
    start.putExtra("remixplus.report", PendingIntent.getBroadcast(context, packageName.hashCode(), report, PendingIntent.FLAG_UPDATE_CURRENT | Installer.MUTABLE));
    reports.edit().remove(packageName).putLong("played:" + packageName, System.currentTimeMillis()).apply();
    main.postDelayed(new Runnable() {
      @Override public void run() {
        if (from != null) {
          start.putExtra("remixplus.started", SystemClock.elapsedRealtime());
          from.startActivity(start);
          if (from != screen) {
            from.finish();
          }
        }
      }
    }, 600);
  }

  void reported(String packageName, String text) {
    if (packageName != null && text != null) {
      reports.edit().putString(packageName, text.length() > 12000 ? text.substring(0, 12000) : text).apply();
      changed();
    }
  }

  /** Text for a bug report: the game, the phone and what the wrapper said. */
  synchronized String reportFor(String packageName) {
    JSONObject g = found.get(packageName);
    String said = reports.getString(packageName, "");
    return (g == null ? "" : g.optString("name") + " " + g.optString("version") + ", " + (g.optString("engine").isEmpty() ? "unknown engine" : g.optString("engine")) + "\n") + packageName + "\n"
        + "app " + games.info(context.getPackageName()).versionName + "\n" + Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE + ", " + (graphics == null ? "" : graphics[0]) + "\n" + Phone.fullRemix() + (said.isEmpty() ? "The wrapper did not report from the game." : said);
  }

  /** Opens the list of devices in the browser. */
  void devices() {
    try {
      if (screen != null) {
        screen.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(DEVICES)));
      }
    } catch (ActivityNotFoundException e) {
      say("No browser was found. The list is at " + DEVICES, true);
    }
  }

  String icon(String packageName) {
    return games.icon(packageName);
  }
}
