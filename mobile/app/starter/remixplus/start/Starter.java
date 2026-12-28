package remixplus.start;

import android.app.Activity;
import android.app.Application;
import android.app.PendingIntent;
import android.content.ActivityNotFoundException;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;

/**
 * Goes into every patched game. Android loads the wrapper for one app at a time, and only Remix Plus Mobile can choose that app.
 * A game that was started from the home screen therefore hands over to Remix Plus Mobile, which starts it again with the wrapper.
 * Android creates a ContentProvider before the first screen of an app, which is the only reason why this is one.
 */
public final class Starter extends ContentProvider implements Application.ActivityLifecycleCallbacks {
  /** When Remix Plus Mobile started the game, in milliseconds since the phone was switched on. */
  static final String STARTED = "remixplus.started";
  private static final String APP = "remixplus.mobile.app";
  private static final long RECENT_MS = 20000;
  /** Where the wrapper sends its report. The screen that draws the game can be another one than the screen that got this. */
  public static PendingIntent report;
  private boolean seen;

  @Override public boolean onCreate() {
    Context app = getContext().getApplicationContext();
    if (app instanceof Application) {
      ((Application) app).registerActivityLifecycleCallbacks(this);
    }
    return true;
  }

  /** Android 10 and later call this before the screen's own onCreate. */
  public void onActivityPreCreated(Activity screen, Bundle state) {
    if (seen) {
      return;
    }
    seen = true;
    Intent start = screen.getIntent();
    if (start == null || !Intent.ACTION_MAIN.equals(start.getAction()) || !start.hasCategory(Intent.CATEGORY_LAUNCHER)) {
      return;
    }
    report = start.getParcelableExtra("remixplus.report");
    // Android keeps the intent, so a game that comes back from the list of recent apps still has the old time in it.
    long ago = SystemClock.elapsedRealtime() - start.getLongExtra(STARTED, Long.MIN_VALUE / 2);
    if (ago >= 0 && ago < RECENT_MS) {
      return;
    }
    try {
      screen.startActivity(new Intent().setClassName(APP, APP + ".StartActivity").putExtra("package", screen.getPackageName()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
    } catch (ActivityNotFoundException | SecurityException e) {
      return;                                             // without Remix Plus Mobile, the game runs as it is
    }
    screen.finishAndRemoveTask();
    Process.killProcess(Process.myPid());
  }

  @Override public void onActivityCreated(Activity screen, Bundle state) { }
  @Override public void onActivityStarted(Activity screen) { }
  @Override public void onActivityResumed(Activity screen) { }
  @Override public void onActivityPaused(Activity screen) { }
  @Override public void onActivityStopped(Activity screen) { }
  @Override public void onActivitySaveInstanceState(Activity screen, Bundle state) { }
  @Override public void onActivityDestroyed(Activity screen) { }

  @Override public Cursor query(Uri uri, String[] columns, String where, String[] values, String order) {
    return null;
  }

  @Override public String getType(Uri uri) {
    return null;
  }

  @Override public Uri insert(Uri uri, ContentValues values) {
    return null;
  }

  @Override public int delete(Uri uri, String where, String[] values) {
    return 0;
  }

  @Override public int update(Uri uri, ContentValues values, String where, String[] arguments) {
    return 0;
  }
}
