package com.mgshd.recomp;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.IOException;

/**
 * The native renderer runs the game's shaders translated for this GPU. The app has none of them: the
 * first start of the game makes them from the player's disc, with libfoxshade.so.
 */
final class FoxShaders {
  /** Changes when the translator makes something else of the same shader. */
  private static final int TRANSLATOR = 1;
  private static final String STARTS = "fox_starts";

  /** Says where the translator is. Returns whether the native renderer can be used. */
  static boolean prepare(Context context) {
    File tool = new File(context.getApplicationInfo().nativeLibraryDir, "libfoxshade.so");
    File folder = new File(context.getExternalFilesDir(null), "native/spirv");
    File stamp = new File(folder.getParentFile(), "translator-" + TRANSLATOR);
    try {
      if (!stamp.isFile()) {
        GameBuilder.delete(folder);
        folder.mkdirs();
        stamp.createNewFile();
      }
      Os.setenv("FOX_SHADE", tool.getPath(), true);
    } catch (IOException | ErrnoException e) {
      Log.e("MGS2", "The shader folder is not ready", e);
      return false;
    }
    return tool.isFile() && folder.isDirectory();
  }

  /**
   * Counts the starts that never showed a picture. After two of them the emulated GPU takes over, which
   * runs on more devices. Returns whether the native renderer may start.
   */
  static boolean mayStart(Context context) {
    int starts = Options.of(context).getInt(STARTS, 0);
    if (starts >= 2) {
      Options.of(context).edit().putBoolean(Options.FOX, false).putInt(STARTS, 0).commit();
      return false;
    }
    Options.of(context).edit().putInt(STARTS, starts + 1).commit();
    return true;
  }

  /** It showed a picture, or the player closed the game before. */
  static void started(Context context) {
    if (Options.of(context).getInt(STARTS, 0) != 0) {
      Options.of(context).edit().putInt(STARTS, 0).commit();
    }
  }

  private FoxShaders() {}
}
