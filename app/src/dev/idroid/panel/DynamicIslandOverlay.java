// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/**
 * Non-interactive pure-black iPhone 18 Pro Max idle Dynamic Island cutout pill drawn above the
 * GPU panel layer when iOS is actively displayed, sized to fit cleanly inside the center gap of
 * expanded Live Activities without obstructing leading/trailing glyphs or stealing touches.
 */
final class DynamicIslandOverlay extends View {
    private static final float WIDTH_FRAC = 0.195f;
    private static final float HEIGHT_FRAC = 0.0365f;
    private static final float TOP_FRAC = 0.0155f;
    private static final long POLL_MS = 500L;

    private final Activity activity;
    private final PanelView panel;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF panelRect = new RectF();
    private final RectF pillRect = new RectF();
    private boolean lastVisible;

    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            boolean now = shouldShow();
            if (now != lastVisible) {
                lastVisible = now;
                invalidate();
            }
            if (isAttachedToWindow()) {
                postDelayed(this, POLL_MS);
            }
        }
    };

    DynamicIslandOverlay(Activity activity, PanelView panel) {
        super(activity);
        this.activity = activity;
        this.panel = panel;
        paint.setColor(Color.BLACK);
        paint.setStyle(Paint.Style.FILL);
        setWillNotDraw(false);
        setClickable(false);
        setFocusable(false);
    }

    private boolean shouldShow() {
        Context c = getContext();
        if (!AppSettings.dynamicIslandProfile(c)) return false;
        if (PanelView.cutoutStyle(c.getSharedPreferences("panel", Context.MODE_PRIVATE)) != 0) return false;
        if (activity != null && activity.isInPictureInPictureMode()) return false;
        if (!panel.showsIos()) return false;
        panel.screen(panelRect);
        return !panelRect.isEmpty() && panelRect.width() > 200f;
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        removeCallbacks(poll);
        post(poll);
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(poll);
        super.onDetachedFromWindow();
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        return false;
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        boolean show = shouldShow();
        lastVisible = show;
        if (!show) return;
        float pillW = panelRect.width() * WIDTH_FRAC;
        float pillH = panelRect.height() * HEIGHT_FRAC;
        float pillTop = panelRect.top + panelRect.height() * TOP_FRAC;
        float pillLeft = panelRect.centerX() - pillW / 2f;
        float radius = pillH / 2f;
        pillRect.set(pillLeft, pillTop, pillLeft + pillW, pillTop + pillH);
        canvas.drawRoundRect(pillRect, radius, radius, paint);
    }
}
