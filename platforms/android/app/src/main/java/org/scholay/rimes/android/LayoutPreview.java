package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import android.view.Gravity;
import java.util.List;
import org.scholay.rimes.core.CustomKeyboardLayout;

/** The layout being edited. A tap selects a key; holding one and moving it onto another swaps them. */
@android.annotation.SuppressLint("ViewConstructor")
final class LayoutPreview extends ViewGroup {
    interface Listener { void select(String id); void swap(String from,String to); }
    private final CustomKeyboardLayout layout; private final Listener listener; private final KeyboardTheme.Palette palette;
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG); private final RectF rect=new RectF(); private final float density;
    private List<CustomKeyboardLayout.Frame> frames=new java.util.ArrayList<>(); private String dragged,over; private float x,y;
    LayoutPreview(Context context,CustomKeyboardLayout layout,KeyboardTheme theme,String selected,Listener listener) {
        super(context); this.layout=layout; this.listener=listener; palette=theme.palette(context); density=getResources().getDisplayMetrics().density; setLayoutDirection(LAYOUT_DIRECTION_LTR); setWillNotDraw(false);
        android.graphics.drawable.GradientDrawable back=new android.graphics.drawable.GradientDrawable(); back.setColor(palette.background); back.setCornerRadius(10*density); setBackground(back);
        for(CustomKeyboardLayout.Key key:layout.keys()) {
            TextView cap=new TextView(context); boolean letter=key.action==CustomKeyboardLayout.Action.CHARACTER,chosen=key.id.equals(selected); cap.setText(key.label()); cap.setGravity(Gravity.CENTER); cap.setMaxLines(2); cap.setPadding(0,0,0,0);
            cap.setTextSize(android.util.TypedValue.COMPLEX_UNIT_DIP,letter?17:12); cap.setTextColor(chosen?palette.accentInk:palette.ink); cap.setAlpha(key.empty() && !chosen?0.5f:1); cap.setTag("layout.key."+key.id); cap.setSelected(chosen);
            cap.setContentDescription(key.empty()?"空槽位":letter?key.label():key.action.title);
            android.graphics.drawable.GradientDrawable shape=new android.graphics.drawable.GradientDrawable(); shape.setColor(chosen?palette.accent:letter || key.action==CustomKeyboardLayout.Action.SPACE?palette.key:palette.functional); shape.setCornerRadius(5*density); cap.setBackground(shape);
            if(listener!=null) {
                cap.setOnClickListener(v -> listener.select(key.id));
                cap.setOnLongClickListener(v -> { dragged=key.id; over=null; performHapticFeedback(HapticFeedbackConstants.LONG_PRESS); getParent().requestDisallowInterceptTouchEvent(true); invalidate(); return true; });
            }
            addView(cap);
        }
    }
    /** After a long press the parent takes over the finger. */
    @Override public boolean onInterceptTouchEvent(MotionEvent event) { x=event.getX(); y=event.getY(); return dragged!=null && event.getActionMasked()!=MotionEvent.ACTION_DOWN; }
    @android.annotation.SuppressLint("ClickableViewAccessibility") // Selection and the arrow buttons offer the same without dragging.
    @Override public boolean onTouchEvent(MotionEvent event) {
        if(dragged==null) return false; x=event.getX(); y=event.getY(); over=null;
        for(CustomKeyboardLayout.Frame frame:frames) if(x>=frame.x*density && x<=(frame.x+frame.width)*density && y>=frame.y*density && y<=(frame.y+frame.height)*density) over=frame.key.id;
        int action=event.getActionMasked();
        if(action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_CANCEL) { String from=dragged,to=over; dragged=over=null; if(action==MotionEvent.ACTION_UP && to!=null && !to.equals(from)) listener.swap(from,to); }
        invalidate(); return true;
    }
    @Override protected void dispatchDraw(Canvas canvas) {
        super.dispatchDraw(canvas); if(dragged==null) return; paint.setColor(palette.accent);
        for(CustomKeyboardLayout.Frame frame:frames) {
            boolean target=frame.key.id.equals(over); if(target || frame.key.id.equals(dragged)) { rect.set(frame.x*density,frame.y*density,(frame.x+frame.width)*density,(frame.y+frame.height)*density); paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth((target?3:1.5f)*density); canvas.drawRoundRect(rect,5*density,5*density,paint); }
            if(frame.key.id.equals(dragged)) { paint.setStyle(Paint.Style.FILL); canvas.drawCircle(x,y-46*density,24*density,paint); paint.setColor(palette.accentInk); paint.setTextSize(18*density); paint.setTextAlign(Paint.Align.CENTER); canvas.drawText(frame.key.label(),x,y-40*density,paint); paint.setColor(palette.accent); }
        }
    }
    @Override protected void onMeasure(int widthSpec,int heightSpec) {
        int width=MeasureSpec.getSize(widthSpec); frames=layout.geometry(Math.max(1,width/density),false); setMeasuredDimension(width,Math.round(layout.height(false)*density));
        for(int i=0;i<frames.size();i++) getChildAt(i).measure(MeasureSpec.makeMeasureSpec(Math.max(1,Math.round(frames.get(i).width*density)),MeasureSpec.EXACTLY),MeasureSpec.makeMeasureSpec(Math.round(frames.get(i).height*density),MeasureSpec.EXACTLY));
    }
    @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
        for(int i=0;i<frames.size();i++) { View child=getChildAt(i); int left=Math.round(frames.get(i).x*density),top=Math.round(frames.get(i).y*density); child.layout(left,top,left+child.getMeasuredWidth(),top+child.getMeasuredHeight()); }
    }
}
