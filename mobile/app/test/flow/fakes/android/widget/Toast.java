package android.widget;
public class Toast { public static final int LENGTH_LONG = 1; public static String shown = ""; private String text; public static Toast makeText(android.content.Context c, CharSequence t, int l) { Toast o = new Toast(); o.text = t.toString(); return o; } public void show() { shown = text; } }
