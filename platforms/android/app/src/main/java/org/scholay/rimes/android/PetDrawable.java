package org.scholay.rimes.android;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.os.SystemClock;
import java.util.Map;

/** The pet acts out what the Buffer output is doing, like the iPhone's status light. */
final class PetDrawable extends Drawable {
    enum State {
        IDLE(0xFF8E8E93,0),WAITING(0xFFFF9500,0.55f),STREAMING(0xFF30B0C7,1.5f),READY(0xFF34C759,1),FAILED(0xFFFF3B30,0);
        final int color; final float speed; State(int color,float speed) { this.color=color; this.speed=speed; }
    }
    /** Rhino movements per state: name, times, or "hold" for a rest of three seconds. */
    private static final String[][] RHINO={{"stand:2","walk:2","sit:-1","hold:3","sit:1","stand:1"},{"wait:1"},{"run:1"},{"cheer:2","jump:1","stand:3"},{"sigh:1"}};
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG); private final RectF frame=new RectF(); private final Context context; private final Runnable tick=this::advance;
    private String theme=""; private Map<String,PetClip> clips; private State state=State.IDLE; private int step,round,picture; private boolean scheduled;
    PetDrawable(Context context) { this.context=context; }
    boolean ready() { return clips!=null; }
    boolean shows(String id) { return theme.equals(id); }
    State state() { return state; }
    /** Reports whether the moving pet can be shown; the caller keeps the still picture otherwise. */
    boolean show(String next,State state,Runnable loaded) {
        boolean changed=!theme.equals(next) || this.state!=state; if(!theme.equals(next)) { theme=next; clips=null; }
        if(clips==null && PetClip.moves(theme)) { clips=PetClip.of(context,theme,loaded); changed|=clips!=null; }
        if(changed) { this.state=state; step=round=picture=0; stop(); schedule(); invalidateSelf(); } return clips!=null;
    }
    private String movement() { return theme.equals("rhino")?RHINO[state.ordinal()][step].split(":")[0]:theme; }
    private int times() { return theme.equals("rhino")?Integer.parseInt(RHINO[state.ordinal()][step].split(":")[1]):1; }
    private PetClip clip() { if(!theme.equals("rhino")) return clips.get(theme); String name=movement(); return clips.get("rhino-"+(name.equals("hold")?"sit":name)); }
    private boolean moving() { return clips!=null && isVisible() && getCallback()!=null && ValueAnimator.areAnimatorsEnabled() && (theme.equals("rhino") || state.speed>0); }
    private void schedule() {
        if(scheduled || !moving()) return; boolean hold=theme.equals("rhino") && movement().equals("hold"); PetClip clip=clip(); int at=times()<0?clip.pictures.size()-1-picture:picture;
        scheduled=true; scheduleSelf(tick,SystemClock.uptimeMillis()+(hold?times()*1000L:Math.round(clip.millis.get(at)/(theme.equals("rhino")?1:state.speed))));
    }
    private void stop() { if(scheduled) { unscheduleSelf(tick); scheduled=false; } }
    private void advance() {
        scheduled=false; if(!moving()) return;
        if(theme.equals("rhino") && movement().equals("hold") || ++picture>=clip().pictures.size()) {
            picture=0; if(theme.equals("rhino") && (movement().equals("hold") || ++round>=Math.abs(times()))) { round=0; step=(step+1)%RHINO[state.ordinal()].length; }
        }
        invalidateSelf(); schedule();
    }
    @Override public boolean setVisible(boolean visible,boolean restart) { boolean changed=super.setVisible(visible,restart); if(visible) schedule(); else stop(); return changed; }
    @Override public void draw(Canvas canvas) {
        if(clips==null) return; android.graphics.Rect box=getBounds(); float side=Math.min(box.width(),box.height()); frame.set(box.exactCenterX()-side/2,box.exactCenterY()-side/2,box.exactCenterX()+side/2,box.exactCenterY()+side/2);
        paint.setColor((state.color&0xFFFFFF)|(state==State.IDLE?0x1C000000:0x38000000)); canvas.drawOval(frame,paint);
        PetClip clip=clip(); int at=picture>=clip.pictures.size()?0:picture; if(times()<0) at=clip.pictures.size()-1-at; frame.inset(side*0.08f,side*0.08f);
        paint.setColor(0xFFFFFFFF); paint.setAlpha(state==State.IDLE && !theme.equals("rhino")?200:255); canvas.drawBitmap(clip.pictures.get(at),null,frame,paint);
    }
    @Override public void setAlpha(int alpha) {} @Override public void setColorFilter(ColorFilter filter) {} @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
