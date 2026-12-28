package android.view;
/** The places are those on the screen, as if every view began at its corner. The index of a finger is also its id. */
public final class MotionEvent {
  public static final int ACTION_DOWN = 0, ACTION_UP = 1, ACTION_MOVE = 2, ACTION_CANCEL = 3, ACTION_POINTER_DOWN = 5, ACTION_POINTER_UP = 6; private final int action, index; private final float[] places;
  public MotionEvent(int action, int index, float... places) { this.action = action; this.index = index; this.places = places; }
  public int getActionMasked() { return action; } public int getActionIndex() { return index; } public int getPointerCount() { return places.length / 2; } public int getPointerId(int i) { return i; }
  public float getRawX() { return places[0]; } public float getRawY() { return places[1]; } public float getX() { return places[0]; } public float getY() { return places[1]; } public float getX(int i) { return places[2 * i]; } public float getY(int i) { return places[2 * i + 1]; }
}
