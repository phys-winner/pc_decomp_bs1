package org.bioshock.port;

import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;

/**
 * Shader compilation panel: a small card in the top-right corner, shown only while the background
 * shader warmup runs and the main menu or the pause menu is the input movie.
 *
 * Native snapshot (GameActivity.nativeShaderProgress): bits 0-29 total, bits 30-59 done,
 * bit 60 compiling, bit 61 main or pause menu open.
 */
final class ShaderProgress {
    static final long COUNT_MASK=(1L<<30)-1;
    static final long COMPILING=1L<<60,MENU=1L<<61;
    /** "Ready" stays this long after the last pipeline, when the panel was on screen at that moment. */
    static final long DONE_HOLD_MS=1600;
    static final long FADE_MS=180;

    static int total(long snapshot) { return (int)(snapshot&COUNT_MASK); }
    static int done(long snapshot) { return (int)Math.min(total(snapshot),(snapshot>>>30)&COUNT_MASK); }
    static boolean compiling(long snapshot) { return (snapshot&COMPILING)!=0&&total(snapshot)>0; }
    static boolean menu(long snapshot) { return (snapshot&MENU)!=0; }
    /** Whole percent, rounded down: 100 only when every pipeline is done. */
    static int percent(long snapshot) {
        int total=total(snapshot);
        return total<=0?0:(int)((long)done(snapshot)*100/total);
    }
    static float fraction(long snapshot) {
        int total=total(snapshot);
        return total<=0?0:Math.min(1f,done(snapshot)/(float)total);
    }

    private long snapshot;
    private long readyUntil;
    /** Total of the last compiling sample: the "ready" card shows it, whatever the final sample says. */
    private int readyTotal;
    private boolean target;
    private float alpha;
    private long fadeFrom;
    private float fadeStart;

    /** Takes a new native snapshot; returns true when the panel must be redrawn. */
    boolean update(long next,long now) {
        long previous=snapshot;
        boolean wasCompiling=compiling(previous);
        snapshot=next;
        if(compiling(next))readyTotal=total(next);
        else if(wasCompiling&&target&&menu(next)&&readyTotal>0)readyUntil=now+DONE_HOLD_MS;
        if(!menu(next)) {
            readyUntil=0;
            // A menu close must not leave the fading card over gameplay/loading.
            boolean redraw=target||alpha>0;
            target=false;
            alpha=fadeStart=0;
            fadeFrom=now-FADE_MS;
            return redraw;
        }
        boolean show=menu(next)&&(compiling(next)||now<readyUntil);
        boolean redraw=show!=target;
        if(show!=target) {
            fadeStart=alpha(now);
            fadeFrom=now;
            target=show;
        }
        if(show&&(percent(previous)!=percent(snapshot)||done(previous)!=done(snapshot)||
                compiling(previous)!=compiling(snapshot)))redraw=true;
        return redraw;
    }

    private float alpha(long now) {
        float t=FADE_MS<=0?1:Math.min(1f,(now-fadeFrom)/(float)FADE_MS);
        alpha=fadeStart+((target?1f:0f)-fadeStart)*t;
        return alpha;
    }
    boolean visible(long now) { return target||alpha(now)>0; }
    boolean animating(long now) { return now-fadeFrom<FADE_MS; }

    // Drawing: own paints, so GameControls' shared paint keeps its state.
    private final Paint fill=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint title=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.SUBPIXEL_TEXT_FLAG);
    private final Paint small=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.SUBPIXEL_TEXT_FLAG);
    private final RectF card=new RectF(),bar=new RectF();
    private LinearGradient sheen;
    private float sheenLeft=Float.NaN,sheenWidth;
    private boolean fonts;

    private static final int CARD=0x121619,EDGE=0xD9B56A,ACCENT=0xD9B56A,ACCENT_DEEP=0xA8823F;
    private static final int TEXT=0xF1EAD9,TRACK=0xFFFFFF;

    private static int argb(int alpha,int rgb) { return Math.max(0,Math.min(255,alpha))<<24|rgb; }

    /**
     * Draws the card with its top-right corner at (right, top), in view pixels.
     * Labels: compiling title, ready title, detail suffix (e.g. "in background").
     */
    void draw(Canvas canvas,float dp,float right,float top,long now,
              String compilingLabel,String readyLabel,String detail) {
        float a=alpha(now);
        if(a<=0)return;
        if(!fonts) {
            fonts=true;
            title.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
            small.setTypeface(Typeface.create("sans-serif",Typeface.NORMAL));
        }
        boolean running=compiling(snapshot);
        int percent=running?percent(snapshot):100;
        float fraction=running?fraction(snapshot):1f;
        String label=running?compilingLabel:readyLabel;
        String percentText=percent+"%";
        String counts=running?done(snapshot)+" / "+total(snapshot)+(detail!=null&&!detail.isEmpty()?"  ·  "+detail:"")
            :readyTotal+" / "+readyTotal;

        float pad=10*dp,gap=10*dp;
        title.setTextSize(12*dp);
        small.setTextSize(10*dp);
        float labelWidth=title.measureText(label),percentWidth=title.measureText("100%");
        float width=Math.max(Math.max(172*dp,small.measureText(counts)+2*pad),labelWidth+gap+percentWidth+2*pad);
        Paint.FontMetrics tm=title.getFontMetrics(),sm=small.getFontMetrics();
        float titleHeight=tm.descent-tm.ascent,smallHeight=sm.descent-sm.ascent;
        float barHeight=3.5f*dp;
        float height=pad+titleHeight+8*dp+barHeight+7*dp+smallHeight+pad*.8f;
        // Slides in by 6 dp while fading.
        float slide=(1-a)*6*dp;
        card.set(right-width,top-slide,right,top-slide+height);
        float radius=9*dp;

        fill.setShader(null);
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(argb(Math.round(0xE0*a),CARD));
        canvas.drawRoundRect(card,radius,radius,fill);
        fill.setStyle(Paint.Style.STROKE);
        fill.setStrokeWidth(Math.max(1,dp));
        fill.setColor(argb(Math.round(0x55*a),EDGE));
        canvas.drawRoundRect(card,radius,radius,fill);
        fill.setStyle(Paint.Style.FILL);

        float baseline=card.top+pad-tm.ascent;
        title.setTextAlign(Paint.Align.LEFT);
        title.setColor(argb(Math.round(255*a),TEXT));
        canvas.drawText(label,card.left+pad,baseline,title);
        title.setTextAlign(Paint.Align.RIGHT);
        title.setColor(argb(Math.round(255*a),ACCENT));
        canvas.drawText(percentText,card.right-pad,baseline,title);
        title.setTextAlign(Paint.Align.LEFT);

        float barTop=card.top+pad+titleHeight+8*dp;
        bar.set(card.left+pad,barTop,card.right-pad,barTop+barHeight);
        fill.setColor(argb(Math.round(0x2A*a),TRACK));
        canvas.drawRoundRect(bar,barHeight*.5f,barHeight*.5f,fill);
        float filled=bar.width()*fraction;
        if(filled>0) {
            if(sheenLeft!=bar.left||sheenWidth!=bar.width()) {
                sheenLeft=bar.left;sheenWidth=bar.width();
                sheen=new LinearGradient(bar.left,0,bar.right,0,0xFF000000|ACCENT_DEEP,0xFF000000|ACCENT,Shader.TileMode.CLAMP);
            }
            bar.right=bar.left+Math.max(filled,barHeight);
            fill.setShader(sheen);
            fill.setAlpha(Math.round(255*a));
            canvas.drawRoundRect(bar,barHeight*.5f,barHeight*.5f,fill);
            fill.setShader(null);
        }

        small.setColor(argb(Math.round(0xA6*a),TEXT));
        canvas.drawText(counts,card.left+pad,bar.bottom+7*dp-sm.ascent,small);
    }
}
