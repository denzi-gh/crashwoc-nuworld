package com.crashwoc.nuworld;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.DialogInterface;
import android.content.Intent;
import android.net.Uri;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.ProgressBar;

final class NuWorldUpdate implements DialogInterface.OnClickListener, DialogInterface.OnCancelListener,
        DialogInterface.OnKeyListener {
    private static final int ASK = 1, LOAD = 2, INSTALL = 3, NO_NETWORK = 4, NO_SPACE = 5, DAMAGED = 6;
    private static final int LATER = 1, YES = 2;
    private static final long MB = 1024 * 1024, REST_MS = 700;

    private final Activity activity;
    private AlertDialog dialog;
    private ProgressBar bar;
    private boolean wanted;
    private long opened;

    NuWorldUpdate(Activity activity) {
        this.activity = activity;
    }

    private static native void answer(int answer);

    void show(int step, String version, long size, int percent) {
        if (step == ASK) {
            ask(version, (size + MB - 1) / MB);
        } else if (!wanted) {
            return;
        } else if (step == LOAD) {
            load(version, percent);
        } else if (step == INSTALL) {
            install();
        } else if (step == NO_NETWORK) {
            fail(R.string.update_network);
        } else if (step == NO_SPACE) {
            fail(R.string.update_space);
        } else if (step == DAMAGED) {
            fail(R.string.update_damaged);
        }
    }

    private void ask(String version, long size) {
        open(new AlertDialog.Builder(activity).setTitle(R.string.update_ask)
                .setMessage(activity.getString(R.string.update_about, version, size))
                .setPositiveButton(R.string.update_yes, this).setNegativeButton(R.string.update_later, this),
                DialogInterface.BUTTON_POSITIVE);
    }

    private void load(String version, int percent) {
        if (bar == null) {
            TypedValue edge = new TypedValue();
            activity.getTheme().resolveAttribute(android.R.attr.dialogPreferredPadding, edge, true);
            int space = TypedValue.complexToDimensionPixelSize(edge.data, activity.getResources().getDisplayMetrics());
            ProgressBar shown = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
            FrameLayout frame = new FrameLayout(activity);
            frame.setPadding(space, space, space, 0);
            frame.addView(shown);
            open(new AlertDialog.Builder(activity).setTitle(activity.getString(R.string.update_loads, version))
                    .setView(frame).setNegativeButton(R.string.update_cancel, this), DialogInterface.BUTTON_NEGATIVE);
            bar = shown;
        }
        bar.setProgress(percent);
    }

    private void install() {
        close();
        Uri file = Uri.parse("content://" + activity.getPackageName() + ".update/" + NuWorldUpdateFile.NAME);
        try {
            activity.startActivity(new Intent(Intent.ACTION_VIEW).setDataAndType(file, NuWorldUpdateFile.TYPE)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (ActivityNotFoundException e) {
            fail(R.string.update_installer);
        }
    }

    private void fail(int why) {
        open(new AlertDialog.Builder(activity).setTitle(R.string.update_failed).setMessage(why)
                .setPositiveButton(android.R.string.ok, null), DialogInterface.BUTTON_POSITIVE);
    }

    private void close() {
        if (dialog != null) {
            dialog.dismiss();
        }
        dialog = null;
        bar = null;
    }

    private void open(AlertDialog.Builder builder, int button) {
        close();
        dialog = builder.setOnCancelListener(this).setOnKeyListener(this).create();
        dialog.setCanceledOnTouchOutside(false);
        Window window = dialog.getWindow();
        View game = activity.getWindow().getDecorView();
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        window.getDecorView().setSystemUiVisibility(game.getSystemUiVisibility());
        dialog.show();
        window.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        dialog.getButton(button).setFocusedByDefault(true);
        opened = SystemClock.uptimeMillis();
    }

    @Override
    public void onClick(DialogInterface shown, int button) {
        wanted = button == DialogInterface.BUTTON_POSITIVE;
        answer(wanted ? YES : LATER);
    }

    @Override
    public boolean onKey(DialogInterface shown, int key, KeyEvent event) {
        return event.getDownTime() < opened + REST_MS;
    }

    @Override
    public void onCancel(DialogInterface shown) {
        wanted = false;
        answer(LATER);
    }
}
