package remixplus.mobile.app;
import android.content.Intent;
/** Stands in for the screen and records what it is asked to open. */
class MainActivity extends android.app.Activity { void refresh() { } void startActivityForResult(Intent i, int code) { opened.add(i); } }
