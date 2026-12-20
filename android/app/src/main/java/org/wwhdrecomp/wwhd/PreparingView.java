package org.wwhdrecomp.wwhd;

import android.app.Activity;
import android.graphics.Color;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * "Preparing shaders": shown while the runtime compiles the known pipelines before the game starts
 * (gfx/vulkan/pipeline_worker.cpp, wait_startup_pipelines). It reads the "DONE TOTAL text" line of
 * gfx/warm_progress.h; "0 0" means ready. Invisible until there is something to prepare.
 */
final class PreparingView extends LinearLayout {
    private static final int POLL_MS = 200;
    private final File file;
    private final TextView text;
    private final ProgressBar bar;

    private static File progressFile(Activity activity) { return new File(activity.getCacheDir(), "game-warm-progress.txt"); }

    /** Before the native library loads: where the runtime writes its progress. */
    static void publishProgressFile(Activity activity) {
        File file = progressFile(activity);
        file.delete();  // the last start's
        try {
            Os.setenv("WWHD_WARM_PROGRESS_FILE", file.getAbsolutePath(), true);
        } catch (ErrnoException e) {
            Log.w("wwhd", "no shader progress", e);
        }
    }

    PreparingView(Activity activity) {
        super(activity);
        file = progressFile(activity);
        setOrientation(VERTICAL);
        setGravity(Gravity.CENTER);
        setBackgroundColor(Color.BLACK);
        setClickable(true);  // the controls below get no touches
        float dp = getResources().getDisplayMetrics().density;
        text = new TextView(activity);
        text.setTextColor(Color.WHITE);
        text.setTextSize(18);
        text.setGravity(Gravity.CENTER);
        addView(text);
        bar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        LayoutParams lp = new LayoutParams((int) (320 * dp), ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = (int) (16 * dp);
        addView(bar, lp);
        setVisibility(GONE);
    }

    private final Runnable poll = new Runnable() {
        @Override public void run() {
            try {
                String[] line = new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8).trim().split(" ", 3);
                int done = Integer.parseInt(line[0]), total = Integer.parseInt(line[1]);
                if (total == 0) {
                    ((ViewGroup) getParent()).removeView(PreparingView.this);
                    return;
                }
                bar.setMax(total);
                bar.setProgress(done);
                text.setText(getContext().getString(R.string.preparing_shaders, done, total));
                setVisibility(VISIBLE);
            } catch (IOException | RuntimeException notYet) {
                // nothing written yet
            }
            postDelayed(this, POLL_MS);
        }
    };

    @Override protected void onAttachedToWindow() { super.onAttachedToWindow(); post(poll); }
    @Override protected void onDetachedFromWindow() { removeCallbacks(poll); super.onDetachedFromWindow(); }
}
