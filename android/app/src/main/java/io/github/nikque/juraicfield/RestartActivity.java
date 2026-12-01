package io.github.nikque.juraicfield;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

// In a process of its own: ends the process of the game that Android was re-creating (JuraicFieldActivity) and starts
// the game again in a new one.
public class RestartActivity extends Activity {
    static final String PID = "pid";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int pid = getIntent().getIntExtra(PID, -1);
        android.util.Log.v("JuraicField", "restart: the process " + pid + " ends, the game starts again");
        if (pid > 0) android.os.Process.killProcess(pid);
        startActivity(new Intent(this, JuraicFieldActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
        Runtime.getRuntime().exit(0);
    }
}
