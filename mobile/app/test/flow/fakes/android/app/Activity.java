package android.app;
public class Activity extends android.content.Context { public final java.util.List<android.content.Intent> opened = new java.util.ArrayList<>(); public boolean finished; public void finish() { finished = true; } @Override public void startActivity(android.content.Intent i) { opened.add(i); } }
