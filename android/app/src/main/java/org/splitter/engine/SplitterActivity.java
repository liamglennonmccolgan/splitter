package org.splitter.engine;

import android.os.Bundle;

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
        // libSDL3.so first, then the game (libmain.so), which links against it.
        return new String[] {"SDL3", "main"};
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
