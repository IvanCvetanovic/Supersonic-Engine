package com.ivancvetanovic.supersonic;

import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.text.util.Linkify;
import android.util.Log;
import android.view.Display;
import android.view.InputDevice;
import android.view.DisplayCutout;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.TextView;

import java.io.File;

/**
 * The engine's activity on Android: NativeActivity, plus the two things only
 * Java can do for it, both on the UI thread where Android requires them.
 *
 * <ul>
 * <li>IMMERSIVE FULLSCREEN. The navigation and status bars are hidden, and hidden
 * again whenever the window regains focus (a swipe from an edge shows them for
 * a moment; Home and back undoes it). NativeActivity's own window flags reach
 * only the status bar.</li>
 * <li>THE SAFE AREA. The window is kept clear of a display cutout, and the
 * insets that still cover it - a bar that is showing, a cutout the system laid
 * it into anyway - are handed to the engine in window pixels
 * (platform/SafeArea.hpp).</li>
 * <li>THE REFRESH RATE a game prefers (WindowControl::SetPreferredRefreshRate):
 * the display mode of that rate at the current resolution, made the window's
 * preferred one. Asked by the engine through JNI, not by a native callback:
 * requestRefreshRate below.</li>
 * <li>A MESSAGE for the player, for a game that cannot start and has no window
 * to draw it in: showMessage and isMessageOpen below, asked and polled by the
 * engine through JNI (Android::ShowMessage).</li>
 * <li>A REPORT of how the last run ended, for a game that opts in (manifest meta-data
 * {@code supersonic.reportUnexpectedExit}, and {@code supersonic.reportLog}, the game's
 * log relative to the files directory): when the system's record says the game's last
 * process crashed, was stopped while on the screen or ended itself with an error, the
 * next start shows what is known (PostMortem.java) and holds the native side's start until
 * the player closes it, so a start that fails again cannot take it off the screen. The
 * title names the game: {@code supersonic.reportTitle} when the manifest sets it, else the
 * application's android:label (the system answers its class or package name when there is
 * none), else a neutral word for a label that cannot be read (ReportText.java).</li>
 * </ul>
 *
 * A game names this class in its manifest instead of android.app.NativeActivity,
 * with the same android.app.lib_name meta-data; its native code is unchanged.
 * Deliberately tiny: everything else stays in C++.
 */
public class SupersonicActivity extends NativeActivity {

    // Implemented in src/platform/android/AndroidApp.cpp.
    private static native void nativeSetSafeArea(int left, int top, int right, int bottom);

    // Implemented in src/platform/android/AndroidApp.cpp: while true, android_main waits (reading
    // its events) before it enters the game.
    private static native void nativeSetHoldStart(boolean hold);

    private boolean mLibraryLoaded;

    // The game's opt-in to the report of an unexpected end (see the class comment).
    private boolean mReportEnabled;
    private String mReportLog = "";
    // The name the report's title uses before the application's label does (supersonic.reportTitle); empty for none.
    private String mReportTitle = "";
    // A file whose presence in the files directory marks a scripted run (the game leaves one for it): its
    // start never meets the report, which nobody would close (supersonic.reportSkipWhenFile).
    private String mReportSkipFile = "";

    // Whether the dialog showMessage made is still on the screen. Read by the
    // engine's thread, set on the UI thread.
    private volatile boolean mMessageOpen;

    @Override
    @SuppressWarnings("deprecation")
    protected void onCreate(Bundle savedInstanceState) {
        // The game's library, loaded through the JNI path so the native method
        // above resolves in it. NativeActivity then opens the same file itself
        // and is handed the same library.
        loadGameLibrary();
        // The report reads the last run's log, which the native side opens (and so overwrites) once
        // it starts: so before super.onCreate, which starts it. The hold keeps the game back until
        // the report is closed.
        final PostMortem.Report report = collectReport();
        super.onCreate(savedInstanceState);

        Window window = getWindow();
        // Never into a display cutout: the window is letterboxed clear of the
        // notch, so everything a game draws - its HUD included - is visible
        // without the game knowing the notch is there. (Laid out into it on
        // the short edges, the picture reached the notch and only what read
        // the safe area moved out of its way.)
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams attributes = window.getAttributes();
            attributes.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER;
            window.setAttributes(attributes);
        }
        // Edge to edge, so the insets below describe the whole window. From
        // API 35 an app targeting 35 is edge to edge already and the call is
        // deprecated; below 30 the layout flags in hideSystemBars do it.
        if (Build.VERSION.SDK_INT >= 30 && Build.VERSION.SDK_INT < 35) {
            window.setDecorFitsSystemWindows(false);
        }

        window.getDecorView().setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View view, WindowInsets insets) {
                reportSafeArea(insets);
                return view.onApplyWindowInsets(insets);
            }
        });
        hideSystemBars();
        if (report != null) {
            // After the decor view is attached: a dialog needs its window.
            window.getDecorView().post(new Runnable() {
                @Override
                public void run() {
                    showReport(report);
                }
            });
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        hideSystemBars();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    /**
     * Offers `text` to the system's share sheet under `title`, with the end of the game's log (when the game
     * names one in {@code supersonic.reportLog}) after it. For a game's own performance readout: the log of an
     * installed app lives in its private files, which no file manager shows on Android 11 and later, so this is
     * the only way a player's measurements reach the developer. Asked by the engine through JNI
     * (Android::ShareText), any thread.
     */
    public void shareText(final String title, final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    StringBuilder body = new StringBuilder(text);
                    String tail = PostMortem.logTailText(SupersonicActivity.this, mReportLog, 60, 220);
                    if (!tail.isEmpty()) body.append("\n\nEnd of the game's log:\n").append(tail);
                    Intent send = new Intent(Intent.ACTION_SEND);
                    send.setType("text/plain");
                    send.putExtra(Intent.EXTRA_SUBJECT, title);
                    send.putExtra(Intent.EXTRA_TEXT, body.toString());
                    startActivity(Intent.createChooser(send, title));
                } catch (RuntimeException e) {
                    Log.w("Supersonic", "[Android] Share: could not be shared: " + e);
                }
            }
        });
    }

    /**
     * Rumble and the phone's own vibrate (S12, stage E), asked by the engine through JNI like requestRefreshRate: deviceId is an Android input device id
     * for a pad's own vibrator and below 0 for the phone's; {@code strength} is 0 to 1; {@code millis} or {@code strength} of 0 cancels what was running.
     * Returns whether a vibrator took it. A game that vibrates needs {@code android.permission.VIBRATE} in its manifest (a pad's own vibrator may not need it,
     * the phone's does); a SecurityException is caught, logged once per call and answered false, as is any other failure: a motor is never worth a crash.
     * One vibrator per device: a pad with two motors is driven as one (the engine sends the stronger of its two).
     */
    public boolean vibrateDevice(int deviceId, long millis, float strength) {
        try {
            Vibrator vibrator = null;
            if (deviceId >= 0) {
                InputDevice device = InputDevice.getDevice(deviceId);
                if (device != null) {
                    vibrator = Build.VERSION.SDK_INT >= 31 ? device.getVibratorManager().getDefaultVibrator() : device.getVibrator();
                }
            } else if (Build.VERSION.SDK_INT >= 31) {
                VibratorManager manager = (VibratorManager) getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
                if (manager != null) vibrator = manager.getDefaultVibrator();
            } else {
                vibrator = (Vibrator) getSystemService(Context.VIBRATOR_SERVICE);
            }
            if (vibrator == null || !vibrator.hasVibrator()) return false;
            if (millis <= 0L || !(strength > 0f)) {
                vibrator.cancel();
                return true;
            }
            int amplitude = VibrationEffect.DEFAULT_AMPLITUDE;
            if (vibrator.hasAmplitudeControl()) {
                amplitude = Math.max(1, Math.min(255, Math.round(strength * 255f)));
            }
            vibrator.vibrate(VibrationEffect.createOneShot(millis, amplitude));
            return true;
        } catch (SecurityException e) {
            Log.w("Supersonic", "[Android] Vibration: not allowed (the manifest needs android.permission.VIBRATE): " + e);
            return false;
        } catch (RuntimeException e) {
            Log.w("Supersonic", "[Android] Vibration: failed: " + e);
            return false;
        }
    }

    /**
     * The display mode for a refresh rate, asked by the engine from its own thread
     * (src/platform/android/AndroidApp.cpp, RequestRefreshRate). Among the modes at
     * the display's current resolution - a rate is not worth a resolution change -
     * {@code hz} 0 picks the highest rate, a positive {@code hz} the nearest to it,
     * and a negative one withdraws the preference (mode 0, the system's choice). The
     * window's preferredDisplayModeId is set on the UI thread, where Android requires
     * window attributes to change; the display may still decide otherwise (a battery
     * saver, a thermal limit). Returns the chosen mode's rate, 0 when none was chosen.
     */
    public float requestRefreshRate(float hz) {
        if (Build.VERSION.SDK_INT < 23) return 0f;
        Display display = currentDisplay();
        if (display == null) return 0f;
        Display.Mode current = display.getMode();

        Display.Mode chosen = null;
        StringBuilder offered = new StringBuilder();
        if (hz >= 0f) {
            for (Display.Mode mode : display.getSupportedModes()) {
                if (mode.getPhysicalWidth() != current.getPhysicalWidth()
                        || mode.getPhysicalHeight() != current.getPhysicalHeight()) {
                    continue;
                }
                if (offered.length() > 0) offered.append(", ");
                offered.append(mode.getRefreshRate()).append(" Hz (mode ").append(mode.getModeId()).append(')');
                if (chosen == null) {
                    chosen = mode;
                } else if (hz == 0f ? mode.getRefreshRate() > chosen.getRefreshRate()
                        : Math.abs(mode.getRefreshRate() - hz) < Math.abs(chosen.getRefreshRate() - hz)) {
                    chosen = mode;
                }
            }
        }

        final int modeId = chosen != null ? chosen.getModeId() : 0;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Window window = getWindow();
                WindowManager.LayoutParams attributes = window.getAttributes();
                attributes.preferredDisplayModeId = modeId;
                window.setAttributes(attributes);
            }
        });

        String asked = hz < 0f ? "no preference" : hz == 0f ? "the highest" : hz + " Hz";
        Log.i("Supersonic", "[Android] Display: refresh rate asked for " + asked + " at "
                + current.getPhysicalWidth() + "x" + current.getPhysicalHeight() + " (now "
                + current.getRefreshRate() + " Hz, mode " + current.getModeId() + "); offered "
                + (offered.length() > 0 ? offered : "nothing asked") + "; preferred mode " + modeId
                + (chosen != null ? " at " + chosen.getRefreshRate() + " Hz." : ", the system's choice."));
        return chosen != null ? chosen.getRefreshRate() : 0f;
    }

    /**
     * A dialog with {@code text} under {@code title} and an OK button, shown on the UI
     * thread; returns at once, and isMessageOpen says when the dialog is gone (closed by
     * the player, or never shown because the window is going). Asked by the engine from
     * its own thread (src/platform/android/AndroidApp.cpp, ShowMessage).
     */
    public void showMessage(final String title, final String text) {
        mMessageOpen = true;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    AlertDialog dialog = new AlertDialog.Builder(SupersonicActivity.this)
                            .setTitle(title)
                            .setMessage(text)
                            .setPositiveButton(android.R.string.ok, null)
                            .create();
                    dialog.setOnDismissListener(new DialogInterface.OnDismissListener() {
                        @Override
                        public void onDismiss(DialogInterface shown) {
                            mMessageOpen = false;
                        }
                    });
                    // Only OK closes it. A player who sees a black screen taps it and presses
                    // Back, and the message must still be there when the dialog appears: a tap
                    // outside it or Back would end the game with nothing read.
                    dialog.setCancelable(false);
                    dialog.setCanceledOnTouchOutside(false);
                    dialog.show();
                    // The text can be copied (a long press), and an address in it can be tapped:
                    // a tester has to send the details line and the phone's model on. Apart from
                    // show(), so that a failure of this garnish cannot be mistaken for a dialog
                    // that never appeared (which ends the wait for it: mMessageOpen).
                    try {
                        TextView message = dialog.findViewById(android.R.id.message);
                        if (message != null) {
                            Linkify.addLinks(message, Linkify.WEB_URLS);
                            message.setTextIsSelectable(true);
                        }
                    } catch (RuntimeException e) {
                        Log.w("Supersonic", "[Android] Message: its text could not be made selectable: " + e);
                    }
                } catch (RuntimeException e) {
                    // The window is already going (a bad window token): there is
                    // nothing to show it on, and nothing to wait for.
                    Log.w("Supersonic", "[Android] Message: could not be shown: " + e);
                    mMessageOpen = false;
                }
            }
        });
    }

    /** Whether the dialog showMessage made is still up. */
    public boolean isMessageOpen() {
        return mMessageOpen;
    }


    /**
     * The report of the last run's unexpected end, or null; when there is one, the native start
     * is held (nativeSetHoldStart) until showReport's dialog has gone.
     */
    private PostMortem.Report collectReport() {
        if (!mReportEnabled || !mLibraryLoaded) return null;
        try {
            PostMortem.Report report = PostMortem.collect(this, mReportLog, mReportTitle);
            if (report == null) return null;
            if (scriptedStart()) {
                // Automation never meets a dialog nobody closes: the end is let go as seen.
                PostMortem.markShown(this, report.endedAt);
                return null;
            }
            nativeSetHoldStart(true);
            return report;
        } catch (Throwable t) {
            Log.w("Supersonic", "[Android] Report: could not be made: " + t);
            return null;
        }
    }

    private boolean scriptedStart() {
        if (mReportSkipFile.isEmpty()) return false;
        try {
            if (new File(getFilesDir(), mReportSkipFile).isFile()) return true;
            File external = getExternalFilesDir(null);
            return external != null && new File(external, mReportSkipFile).isFile();
        } catch (RuntimeException e) {
            return false;
        }
    }

    private void releaseStart() {
        try {
            nativeSetHoldStart(false);
        } catch (Throwable t) {
            Log.w("Supersonic", "[Android] Report: could not release the start: " + t);
        }
    }

    /**
     * The report in a dialog with OK (which lets the game start) and Share (the longer text, to
     * any app). Like showMessage it closes only with a button: a tap outside it or Back must not
     * lose it.
     */
    private void showReport(final PostMortem.Report report) {
        try {
            final AlertDialog dialog = new AlertDialog.Builder(this)
                    .setTitle(report.title)
                    .setMessage(report.shown)
                    .setPositiveButton(android.R.string.ok, null)
                    .setNeutralButton(report.shareLabel, null)
                    .create();
            dialog.setCancelable(false);
            dialog.setCanceledOnTouchOutside(false);
            dialog.setOnDismissListener(new DialogInterface.OnDismissListener() {
                @Override
                public void onDismiss(DialogInterface shown) {
                    releaseStart();
                }
            });
            dialog.show();
            // On the screen: this end is not offered again.
            PostMortem.markShown(this, report.endedAt);
            try {
                // Set after show(): a button's listener given earlier closes the dialog.
                Button share = dialog.getButton(AlertDialog.BUTTON_NEUTRAL);
                if (share != null) {
                    share.setOnClickListener(new View.OnClickListener() {
                        @Override
                        public void onClick(View view) {
                            try {
                                Intent send = new Intent(Intent.ACTION_SEND);
                                send.setType("text/plain");
                                send.putExtra(Intent.EXTRA_SUBJECT, report.title);
                                send.putExtra(Intent.EXTRA_TEXT, report.shared);
                                startActivity(Intent.createChooser(send, report.shareLabel));
                            } catch (RuntimeException e) {
                                Log.w("Supersonic", "[Android] Report: could not be shared: " + e);
                            }
                        }
                    });
                }
                TextView message = dialog.findViewById(android.R.id.message);
                if (message != null) {
                    message.setTextIsSelectable(true);
                    message.setTypeface(Typeface.MONOSPACE);
                    message.setTextSize(10f);
                }
            } catch (RuntimeException e) {
                Log.w("Supersonic", "[Android] Report: its buttons or text could not be set up: " + e);
            }
        } catch (RuntimeException e) {
            // The window is going: nothing to show it on, and nobody to wait for.
            Log.w("Supersonic", "[Android] Report: could not be shown: " + e);
            releaseStart();
        }
    }

    @SuppressWarnings("deprecation")
    private Display currentDisplay() {
        if (Build.VERSION.SDK_INT >= 30) return getDisplay();
        return getWindowManager().getDefaultDisplay();
    }

    private void loadGameLibrary() {
        String name = "main";
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(
                    getIntent().getComponent(), PackageManager.GET_META_DATA);
            if (info.metaData != null) {
                String declared = info.metaData.getString("android.app.lib_name");
                if (declared != null) name = declared;
                mReportEnabled = info.metaData.getBoolean("supersonic.reportUnexpectedExit", false);
                String reportLog = info.metaData.getString("supersonic.reportLog");
                if (reportLog != null) mReportLog = reportLog;
                // A string, as reportLog and reportSkipWhenFile are: a value the manifest compiler stores as another
                // type (digits, true, 1.5, a #colour) reads as absent here, and the application's label is used
                // instead. android:value="@string/name" keeps such a name a string.
                String reportTitle = info.metaData.getString("supersonic.reportTitle");
                if (reportTitle != null) mReportTitle = reportTitle;
                String skipFile = info.metaData.getString("supersonic.reportSkipWhenFile");
                if (skipFile != null) mReportSkipFile = skipFile;
            }
        } catch (PackageManager.NameNotFoundException e) {
            // NativeActivity's own default, which it will look for anyway.
        }
        try {
            System.loadLibrary(name);
            mLibraryLoaded = true;
        } catch (UnsatisfiedLinkError e) {
            // NativeActivity reports a library it cannot load, and says why.
            mLibraryLoaded = false;
        }
    }

    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        Window window = getWindow();
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.systemBars());
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            window.getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    // What is covered now: the cutout, and the bars only while they show (a
    // hidden bar covers nothing, and reserving room for one would push every
    // control in for a bar the player swiped away).
    @SuppressWarnings("deprecation")
    private void reportSafeArea(WindowInsets insets) {
        if (!mLibraryLoaded) return;
        int left;
        int top;
        int right;
        int bottom;
        if (Build.VERSION.SDK_INT >= 30) {
            Insets covered = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            left = covered.left;
            top = covered.top;
            right = covered.right;
            bottom = covered.bottom;
        } else {
            left = insets.getSystemWindowInsetLeft();
            top = insets.getSystemWindowInsetTop();
            right = insets.getSystemWindowInsetRight();
            bottom = insets.getSystemWindowInsetBottom();
            if (Build.VERSION.SDK_INT >= 28) {
                DisplayCutout cutout = insets.getDisplayCutout();
                if (cutout != null) {
                    left = Math.max(left, cutout.getSafeInsetLeft());
                    top = Math.max(top, cutout.getSafeInsetTop());
                    right = Math.max(right, cutout.getSafeInsetRight());
                    bottom = Math.max(bottom, cutout.getSafeInsetBottom());
                }
            }
        }
        nativeSetSafeArea(left, top, right, bottom);
    }
}
