package remixplus.mobile.app;

import android.app.Activity;
import android.os.Bundle;

/** A patched game that was started from the home screen opens this. It switches the wrapper on for the game and starts it again. */
public final class StartActivity extends Activity {
  @Override protected void onCreate(Bundle state) {
    super.onCreate(state);
    App.get(this).startFromHome(this, getIntent().getStringExtra("package"));
  }
}
