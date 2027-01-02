package com.mgshd.recomp;

import android.app.KeyguardManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.hardware.input.InputManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.TextView;

import org.libsdl.app.SDLControllerManager;

import dev.rexglue.app.ReXActivity;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/** Runs the game with the launcher's choices. */
public class GameActivity extends ReXActivity {
  @Override
  protected void onCreate(Bundle state) {
    Game.of(this);
    showFps = Options.fps(this);
    if (Game.of(this).gyro) {
      gyro = new GyroAim(this);
    }
    boolean native3d = Options.fox(this) && FoxShaders.prepare(this) && FoxShaders.mayStart(this);
    try {
      Os.setenv("MGS2_SINGLE_PASS", Options.fastGraphics(this) ? "1" : "0", true);
      Os.setenv("MGS2_COLORS", Look.colors(), true);
      Os.setenv("FOX_RENDERER", native3d ? "1" : "0", true);
      Os.setenv("MGS2_FPS", Options.fps(this) ? "1" : "0", true);
      if (Options.record(this) > 0) {
        Os.setenv("MGS2_BLACKBOX_DIR", new File(getFilesDir(), "blackbox").getAbsolutePath(), true);
      }
      if (Options.record(this) > 1) {
        Os.setenv("MGS2_BLACKBOX_WATCH", "1", true);  // slows the game down
      }
      Os.setenv("MGS2_PERF", Options.record(this) > 0 ? "1" : "0", true);
    } catch (ErrnoException e) {
      Log.e("MGS2", "The options were not set", e);
    }
    Drivers.Driver driver = Drivers.selected(this);
    if (driver != null) {
      try {
        // main.cpp opens the driver with these.
        // Turnip reads its flags again when this file changes. See DriverModeTuner in perf.cpp.
        File flags = new File(new File(getFilesDir(), "turnip"), "flags");
        flags.getParentFile().mkdirs();
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(flags)) {
          out.write("sysmem".getBytes());
        }
        Os.setenv("TU_DEBUG_FILE", flags.getAbsolutePath(), true);
        if (Options.record(this) > 1) {
          Os.setenv("MGS2_TEST_DRIVER_MODES", "1", true);
        }
        Os.setenv("MGS2_DRIVER_DIR", driver.folder.getAbsolutePath() + "/", true);
        Os.setenv("MGS2_DRIVER_LIBRARY", driver.library, true);
        Os.setenv("MGS2_DRIVER_NAME", driver.name, true);
        Os.setenv("MGS2_HOOK_DIR", getApplicationInfo().nativeLibraryDir + "/", true);
      } catch (ErrnoException | java.io.IOException e) {
        Log.e("MGS2", "The driver was not selected", e);
      }
    }
    super.onCreate(state);
    fillScreen();
    if (native3d && mLayout != null) {
      mLayout.post(fpsUpdate);
    }
    IntentFilter screen = new IntentFilter(Intent.ACTION_SCREEN_OFF);
    screen.addAction(Intent.ACTION_SCREEN_ON);
    screen.addAction(Intent.ACTION_USER_PRESENT);
    registerReceiver(new BroadcastReceiver() {
      @Override
      public void onReceive(Context context, Intent intent) {
        checkScreen();
      }
    }, screen);
    watch.post(screenCheck);
  }

  private final Runnable hideBars = () -> {
    // SDL sets the opposite while its window is not full screen yet.
    getWindow().clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
    getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
    WindowInsetsController bars = getWindow().getInsetsController();
    if (bars != null) {
      bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
      bars.hide(WindowInsets.Type.systemBars());
    }
  };

  /**
   * SDL hides the bars of Android once, and they can come back. They must neither stay nor take
   * space from the picture.
   */
  private void fillScreen() {
    getWindow().setDecorFitsSystemWindows(false);
    WindowManager.LayoutParams attributes = getWindow().getAttributes();
    attributes.layoutInDisplayCutoutMode =
        WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
    getWindow().setAttributes(attributes);
    View decor = getWindow().getDecorView();
    decor.setOnApplyWindowInsetsListener((view, insets) -> {
      if (insets.isVisible(WindowInsets.Type.statusBars())
          || insets.isVisible(WindowInsets.Type.navigationBars())) {
        view.removeCallbacks(hideBars);
        view.postDelayed(hideBars, 500);
      }
      // No view gets a margin for them.
      return WindowInsets.CONSUMED;
    });
    decor.post(hideBars);
  }

  @Override
  public void onWindowFocusChanged(boolean focused) {
    super.onWindowFocusChanged(focused);
    // Under Android's quick settings the game has to leave the GPU to them, or they stutter.
    covered = !focused;
    updatePause();
    if (focused) {
      fillScreen();
    }
  }

  /** The game's library is in the app, or in private storage if it was built on this device. */
  @Override
  public void loadLibraries() {
    if (BuildService.isIncluded(this)) {
      super.loadLibraries();
      return;
    }
    System.load(BuildService.library(this).getPath());
    // The runtime opens these by name when the game does, and finds them if they are loaded.
    for (GameBuilder.Program program : Game.of(this).recipe.programs) {
      if (!program.name.equals(Game.of(this).id)) {
        System.load(new File(BuildService.library(this).getParentFile(),
            Game.of(this).recipe.library(program)).getPath());
      }
    }
    System.loadLibrary("SDL3");
    System.loadLibrary("rexbase");
  }

  @Override
  protected String getMainSharedObject() {
    return BuildService.isIncluded(this) ? super.getMainSharedObject()
                                         : BuildService.library(this).getPath();
  }

  private PauseView menu;
  private boolean inBackground, covered, locked, showFps;

  /**
   * With the screen locked, Android can still say that the app is in front again (it did on a Retroid
   * Pocket 6), and the game went on unseen, with the fans off. So the screen itself is asked, also now
   * and then, in case a message about it does not come.
   */
  private void checkScreen() {
    Display display = getDisplay();
    boolean now = !getSystemService(PowerManager.class).isInteractive()
        || getSystemService(KeyguardManager.class).isKeyguardLocked()
        || display != null && display.getState() == Display.STATE_OFF;
    if (now != locked) {
      locked = now;
      updatePause();
    }
  }

  private final Handler watch = new Handler(Looper.getMainLooper());
  private final Runnable screenCheck = new Runnable() {
    @Override
    public void run() {
      checkScreen();
      watch.postDelayed(this, 2000);
    }
  };
  /** Null for a game that does not use it. */
  private GyroAim gyro;

  private static native void nativeDrawDistance(int level);
  private static native void nativeShading(int level);
  private static native void nativeGpuTest();

  private static native void nativeSetPaused(boolean paused);
  private static native void nativeShowFps(boolean show);
  private static native int nativeFps();
  private static native int nativeShadersLeft();
  private static native boolean nativeIsPromptShown();
  private static native void nativeFrameLimit(int fps);
  private static native void nativeStealthPad(boolean on);
  private static native void nativeTouch(int buttons, int leftTrigger, int rightTrigger, int leftStick,
      int rightStick);

  private TouchPad touchPad;
  private TextView fpsView;
  private boolean preparingGraphics;

  /** The native renderer does not draw the engine's own counter, so this one stands in for it. */
  private final Runnable fpsUpdate = new Runnable() {
    @Override
    public void run() {
      if (mLayout == null || isFinishing()) {
        return;
      }
      if (fpsView == null) {
        fpsView = new TextView(GameActivity.this);
        fpsView.setTextColor(0xffffffff);
        fpsView.setBackgroundColor(0x73000000);
        fpsView.setTextSize(16);
        fpsView.setPadding(16, 4, 16, 4);
        android.widget.RelativeLayout.LayoutParams place =
            new android.widget.RelativeLayout.LayoutParams(-2, -2);
        place.addRule(android.widget.RelativeLayout.CENTER_HORIZONTAL);
        place.topMargin = 8;
        mLayout.addView(fpsView, place);
      }
      int fps = -1, left = 0;
      try {
        fps = nativeFps();
        left = nativeShadersLeft();
      } catch (UnsatisfiedLinkError e) {
        // The game is not loaded yet.
      }
      if (fps > 0) {
        FoxShaders.started(GameActivity.this);
      }
      // Hundreds on the first start, a handful when the game brings new ones later.
      boolean preparing = left > 15 || preparingGraphics && left > 0;
      preparingGraphics = preparing;
      fpsView.setVisibility(preparing || showFps && fps >= 0 ? View.VISIBLE : View.GONE);
      fpsView.setText(preparing ? "Preparing the graphics, only this once: " + left + " left" : fps + " FPS");
      fpsView.postDelayed(this, 500);
    }
  };

  private final InputManager.InputDeviceListener gamepads = new InputManager.InputDeviceListener() {
    @Override
    public void onInputDeviceAdded(int id) {
      updateTouch();
    }

    @Override
    public void onInputDeviceRemoved(int id) {
      updateTouch();
    }

    @Override
    public void onInputDeviceChanged(int id) {
      updateTouch();
    }
  };

  private static boolean hasGamepad() {
    for (int id : InputDevice.getDeviceIds()) {
      InputDevice device = InputDevice.getDevice(id);
      // Some phones have a sensor that says it is a gamepad, so it needs a stick too.
      if (device != null && !device.isVirtual() && device.supportsSource(InputDevice.SOURCE_GAMEPAD)
          && device.getMotionRange(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK) != null) {
        return true;
      }
    }
    return false;
  }

  /** Shows or hides the touch controls. They are away while the menu is open. */
  private void updateTouch() {
    if (mLayout == null) {
      return;
    }
    int choice = TouchChoice.get(this);
    boolean wanted = menu == null && (choice == TouchChoice.ALWAYS
        || choice == TouchChoice.WITHOUT_GAMEPAD && !hasGamepad());
    if (wanted && touchPad == null) {
      touchPad = new TouchPad(this, (buttons, leftTrigger, rightTrigger, leftStick, rightStick) -> {
        try {
          nativeTouch(buttons, leftTrigger, rightTrigger, leftStick, rightStick);
        } catch (UnsatisfiedLinkError e) {
          Log.w("MGS2", "The game is not loaded yet");
        }
      }, this::openMenu, () -> {
        try {
          return nativeIsPromptShown();
        } catch (UnsatisfiedLinkError e) {
          return false;
        }
      });
      mLayout.addView(touchPad, new ViewGroup.LayoutParams(-1, -1));
    } else if (!wanted && touchPad != null) {
      touchPad.releaseAll();
      mLayout.removeView(touchPad);
      touchPad = null;
    }
  }

  private SharedPreferences inGame() {
    return getSharedPreferences("in_game", MODE_PRIVATE);
  }

  /** The game stands still while the menu is open or the app is not on the screen. */
  private void updatePause() {
    updateTouch();
    boolean paused = menu != null || inBackground || covered || locked;
    if (gyro != null) {
      gyro.update(!paused);
    }
    // While the game stands still the device may turn its screen off as it does elsewhere.
    if (paused) {
      getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    } else {
      getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
    try {
      nativeSetPaused(paused);
      if (Game.of(this).stealthPad) {
        nativeStealthPad(inGame().getBoolean("stealth_pad", false));
      }
      if (Game.of(this).drawDistance) {
        nativeDrawDistance(drawDistance());
      }
      if (Game.of(this).shading) {
        nativeShading(shading());
      }
      if (Game.of(this).frameLimit) {
        nativeFrameLimit(inGame().getInt("frame_rate", 60));
      }
    } catch (UnsatisfiedLinkError e) {
      Log.w("MGS2", "The game is not loaded yet");
    }
  }

  private void openMenu() {
    if (menu != null || mLayout == null) {
      return;
    }
    menu = new PauseView(this);
    menu.addRow("Return to game", this::closeMenu);
    TextView fps = menu.addRow("Frame rate counter", null);
    fps.setText(showFps ? "On" : "Off");
    ((View) fps.getParent()).setOnClickListener(row -> {
      // For this run. The start screen has the lasting choice.
      showFps = !showFps;
      nativeShowFps(showFps);
      fps.setText(showFps ? "On" : "Off");
    });
    if (gyro != null && gyro.isAvailable()) {
      TextView aiming = menu.addRow("Gyro aiming", null);
      TextView speed = menu.addRow("Gyro sensitivity", null);
      aiming.setText(gyro.isOn() ? "On" : "Off");
      speed.setText(gyro.sensitivity() + "%");
      ((View) aiming.getParent()).setOnClickListener(row -> {
        gyro.toggle();
        aiming.setText(gyro.isOn() ? "On" : "Off");
      });
      ((View) speed.getParent()).setOnClickListener(row -> {
        gyro.nextSensitivity();
        speed.setText(gyro.sensitivity() + "%");
      });
    }
    if (Game.of(this).stealthPad) {
      TextView walk = menu.addRow("D-pad stealth walk", null);
      walk.setText(inGame().getBoolean("stealth_pad", false) ? "On" : "Off");
      ((View) walk.getParent()).setOnClickListener(row -> {
        boolean on = !inGame().getBoolean("stealth_pad", false);
        inGame().edit().putBoolean("stealth_pad", on).apply();
        nativeStealthPad(on);
        walk.setText(on ? "On" : "Off");
      });
    }
    if (Game.of(this).frameLimit) {
      TextView limit = menu.addRow("Frame rate", null);
      limit.setText(rateName(inGame().getInt("frame_rate", 60)));
      ((View) limit.getParent()).setOnClickListener(row -> {
        int rate = inGame().getInt("frame_rate", 60);
        rate = rate == 30 ? 40 : rate == 40 ? 60 : 30;
        inGame().edit().putInt("frame_rate", rate).apply();
        nativeFrameLimit(rate);
        limit.setText(rateName(rate));
      });
    }
    if (Game.of(this).drawDistance) {
      TextView distance = menu.addRow("Draw distance", null);
      distance.setText(DISTANCES[drawDistance()]);
      ((View) distance.getParent()).setOnClickListener(row -> {
        int next = (drawDistance() + 1) % DISTANCES.length;
        inGame().edit().putInt("draw_distance", next).apply();
        nativeDrawDistance(next);
        distance.setText(DISTANCES[next]);
      });
    }
    if (Game.of(this).shading) {
      TextView quality = menu.addRow("Shading", null);
      quality.setText(SHADINGS[shading()]);
      ((View) quality.getParent()).setOnClickListener(row -> {
        int next = (shading() + 1) % SHADINGS.length;
        inGame().edit().putInt("shading", next).apply();
        nativeShading(next);
        quality.setText(SHADINGS[next]);
      });
    }
    if (Game.of(this).gpuTest) {
      TextView test = menu.addRow("GPU test (20 s)", null);
      test.setText("Start");
      ((View) test.getParent()).setOnClickListener(row -> {
        nativeGpuTest();
        test.setText("Runs when you continue");
      });
    }
    TextView touch = menu.addRow("Touch controls", null);
    touch.setText(TouchChoice.name(this));
    ((View) touch.getParent()).setOnClickListener(row -> {
      TouchChoice.next(this);
      touch.setText(TouchChoice.name(this));
    });
    menu.addRow("Quit game", this::quit).setText("Unsaved progress is lost");
    mLayout.addView(menu, new ViewGroup.LayoutParams(-1, -1));
    menu.focusFirst();
    updatePause();
  }

  private static final String[] DISTANCES = {"Original", "Further", "Far, slower", "Furthest, slowest"};

  private int drawDistance() {
    return Math.floorMod(inGame().getInt("draw_distance", 0), DISTANCES.length);
  }

  private static final String[] SHADINGS = {"Full", "Faster, softer", "Fastest, softest"};

  private int shading() {
    return Math.floorMod(inGame().getInt("shading", 0), SHADINGS.length);
  }

  private static String rateName(int rate) {
    return (rate == 0 ? 60 : rate) + " FPS";
  }

  private void closeMenu() {
    if (menu == null) {
      return;
    }
    mLayout.removeView(menu);
    menu = null;
    if (mSurface != null) {
      // After a gamepad's buttons Android would draw a frame around what has the focus.
      mSurface.setDefaultFocusHighlightEnabled(false);
      mSurface.requestFocus();
    }
    updatePause();
  }

  private void quit() {
    FoxShaders.started(this);
    startActivity(new Intent(this, LauncherActivity.class)
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP));
    finishAndRemoveTask();
    // The game has its own process, and it does not end by itself.
    new Handler(Looper.getMainLooper())
        .postDelayed(() -> Process.killProcess(Process.myPid()), 300);
  }

  @Override
  public boolean dispatchKeyEvent(KeyEvent event) {
    int key = event.getKeyCode();
    boolean up = event.getAction() == KeyEvent.ACTION_UP;
    if (key == KeyEvent.KEYCODE_BACK) {
      // A gamepad's B sends Back too if nothing took it. In the game it is only B.
      if (up && !event.isCanceled() && (event.getFlags() & KeyEvent.FLAG_FALLBACK) == 0) {
        if (menu == null) {
          openMenu();
        } else {
          closeMenu();
        }
      }
      return true;
    }
    if (menu == null) {
      return super.dispatchKeyEvent(event);
    }
    if (up) {
      // Or a button held when the menu opened would stay down in the game.
      SDLControllerManager.onNativePadUp(event.getDeviceId(), key, event.getScanCode());
    }
    if (key == KeyEvent.KEYCODE_BUTTON_B) {
      if (up) {
        closeMenu();
      }
      return true;
    }
    if (key == KeyEvent.KEYCODE_BUTTON_A) {
      View chosen = menu.findFocus();
      if (up && chosen != null) {
        chosen.performClick();
      }
      return true;
    }
    return getWindow().superDispatchKeyEvent(event);
  }

  @Override
  public boolean dispatchGenericMotionEvent(MotionEvent event) {
    if (menu != null && event.isFromSource(InputDevice.SOURCE_JOYSTICK)) {
      // The game learns that a stick was let go. Android turns the event into arrow keys.
      SDLControllerManager.handleJoystickMotionEvent(event);
    }
    return super.dispatchGenericMotionEvent(event);
  }

  /** The gesture for Back. */
  @Override
  public void onBackPressed() {
    if (menu == null) {
      openMenu();
    } else {
      closeMenu();
    }
  }

  @Override
  protected void onPause() {
    inBackground = true;
    if (touchPad != null) {
      touchPad.releaseAll();
    }
    getSystemService(InputManager.class).unregisterInputDeviceListener(gamepads);
    updatePause();
    super.onPause();
  }

  @Override
  protected void onResume() {
    super.onResume();
    inBackground = false;
    getSystemService(InputManager.class).registerInputDeviceListener(gamepads, null);
    updatePause();
  }

  /**
   * However the game is closed (from the recent apps, by the system, by another launcher), its process
   * ends here. Only "Quit game" did that before. SDL asks the game to end instead, which it does not do
   * by itself: it went on unseen and made the device hot.
   */
  @Override
  protected void onDestroy() {
    FoxShaders.started(this);
    Process.killProcess(Process.myPid());
    super.onDestroy();  // (not reached)
  }

  @Override
  protected String[] getArguments() {
    List<String> args = new ArrayList<>();
    String disc = Options.of(this).getString(Options.DISC, "");
    if (!disc.isEmpty()) {
      args.add("--title.game_root=" + disc);
    }
    args.add("--gpu.vulkan.hoist_uploads=" + Options.fastGraphics(this));
    args.add("--gpu.vulkan.trim_render_area=" + Options.fastGraphics(this));
    args.add("--gpu.vulkan.specialize_plain_state=" + Options.fastGraphics(this));
    args.add("--gpu.vulkan.cpu_visibility=" + Options.fastGraphics(this));
    if (Options.record(this) > 1) {
      File logs = new File(getExternalFilesDir(null), Game.of(this).id + "/logs");
      args.add("--perf.counters_csv=" + logs + "/frames-" + System.currentTimeMillis() / 1000 + ".csv");
      args.add("--perf.gpu_timing=true");
    }
    return args.toArray(new String[0]);
  }
}
