package io.github.nikque.juraicfield;

import android.content.Intent;
import org.libsdl.app.SDLActivity;

// The activity of the game: SDL's, which loads libSDL3.so and libmain.so (the game, CMakeLists.txt) and calls main.
public class JuraicFieldActivity extends SDLActivity {
    // Android re-creates the activity when the paths of the resources change (an overlay the system turns on, a theme),
    // which configChanges cannot hold; SDL ends the program then. The program is started again, fresh, in a new process
    // (RestartActivity) instead of being left closed.
    @Override
    protected void onDestroy() {
        if (isChangingConfigurations()) {
            startActivity(new Intent(this, RestartActivity.class)
                    .putExtra(RestartActivity.PID, android.os.Process.myPid())
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        }
        super.onDestroy();
    }
}
