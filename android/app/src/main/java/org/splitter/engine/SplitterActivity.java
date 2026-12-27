package org.splitter.engine;

import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;

import org.libsdl.app.SDLActivity;

/**
 * Starts a Splitter game. SDL's activity does the platform work; this only
 * says which native code to run and passes command-line flags through.
 *
 * Flags come from the launch intent, for example:
 *   adb shell am start -n org.splitter.rts/org.splitter.engine.SplitterActivity \
 *       --es args "--frames 600"
 */
public class SplitterActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // libSDL3.so first, then the game, which links against it. SDL calls main() in the last.
        return new String[] {"SDL3", gameLibrary()};
    }

    /** The game's library, named by the manifest ("splitter_rts" for libsplitter_rts.so). */
    private String gameLibrary() {
        try {
            ApplicationInfo info = getPackageManager().getApplicationInfo(
                    getPackageName(), PackageManager.GET_META_DATA);
            String name = info.metaData != null ? info.metaData.getString("splitter.library") : null;
            return name != null ? name : "main";
        } catch (PackageManager.NameNotFoundException e) {
            return "main";
        }
    }

    @Override
    protected String getMainFunction() {
        // Games define a plain main() (SDL_MAIN_HANDLED), not SDL_main.
        return "main";
    }

    @Override
    protected String[] getArguments() {
        String args = getIntent() != null ? getIntent().getStringExtra("args") : null;
        if (args == null || args.trim().isEmpty()) {
            return new String[0];
        }
        return args.trim().split("\\s+");
    }
}
