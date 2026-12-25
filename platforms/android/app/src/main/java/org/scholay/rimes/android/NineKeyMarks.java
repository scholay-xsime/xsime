package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import java.util.function.Consumer;
import org.scholay.rimes.core.KeyboardLayout;
import org.scholay.rimes.core.PunctuationLayout;

/**
 * The nine-key layout's left column: one cap over three rows that scrolls through the marks,
 * one tap for one mark. The touch area is wider than the cap, like every other key's.
 */
final class NineKeyMarks extends ScrollView {
    private final LinearLayout list;
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF cap=new RectF();
    private final android.graphics.Path clip=new android.graphics.Path();
    private KeyboardTheme theme; private KeyboardTheme.Palette palette; private int uiMode=-1;
    private boolean classic; private int capX,capWidth;
    NineKeyMarks(Context context,Consumer<String> action) {
        super(context); setVerticalScrollBarEnabled(false); setOverScrollMode(OVER_SCROLL_NEVER); setWillNotDraw(false);
        setContentDescription("中文标点"); setTag("keyboard.nineKey.marks");
        list=new LinearLayout(context); list.setOrientation(LinearLayout.VERTICAL); addView(list,new LayoutParams(-1,-2));
        for(String mark:PunctuationLayout.NINE_MARKS) {
            android.widget.Button item=new android.widget.Button(context); item.setText(mark); item.setContentDescription(mark); item.setTag("keyboard.nineKey.mark."+mark);
            item.setAllCaps(false); item.setMinWidth(0); item.setMinimumWidth(0); item.setMinHeight(0); item.setMinimumHeight(0); item.setPadding(0,0,0,0);
            item.setStateListAnimator(null); item.setIncludeFontPadding(false); item.setGravity(Gravity.CENTER); item.setTextSize(android.util.TypedValue.COMPLEX_UNIT_DIP,20);
            item.setOnClickListener(view -> { view.performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP); action.accept(mark); });
            list.addView(item,new LinearLayout.LayoutParams(-1,1));
        }
    }
    void render(KeyboardTheme theme,boolean classic) {
        int mode=getResources().getConfiguration().uiMode;
        if(this.theme==theme && this.classic==classic && uiMode==mode) return;
        this.theme=theme; this.classic=classic; uiMode=mode; palette=theme.palette(getContext());
        for(int i=0;i<list.getChildCount();i++) {
            android.widget.Button item=(android.widget.Button)list.getChildAt(i);
            item.setTextColor(new android.content.res.ColorStateList(new int[][]{{android.R.attr.state_pressed},{}},new int[]{palette.accentInk,palette.ink}));
            StateListDrawable background=new StateListDrawable(); background.addState(new int[]{android.R.attr.state_pressed},new ColorDrawable(palette.accent)); item.setBackground(background);
        }
        invalidate();
    }
    void cap(int x,int width) { if(capX!=x || capWidth!=width) { capX=x; capWidth=width; invalidate(); } }
    @Override protected void onMeasure(int widthSpec,int heightSpec) {
        int height=Math.max(1,Math.round(View.MeasureSpec.getSize(heightSpec)/(float)KeyboardLayout.VISIBLE_MARKS));
        for(int i=0;i<list.getChildCount();i++) list.getChildAt(i).getLayoutParams().height=height;
        list.forceLayout(); super.onMeasure(widthSpec,heightSpec);
    }
    @Override protected void dispatchDraw(Canvas canvas) {
        if(palette==null) return;
        float density=getResources().getDisplayMetrics().density,radius=7.15f*density,top=getScrollY();
        cap.set(capX,top+0.5f*density,capX+capWidth,top+getHeight()-0.5f*density);
        paint.setColor(palette.key); canvas.drawRoundRect(cap,radius,radius,paint);
        clip.rewind(); clip.addRoundRect(cap,radius,radius,android.graphics.Path.Direction.CW);
        int saved=canvas.save(); canvas.clipPath(clip); super.dispatchDraw(canvas);
        paint.setColor((palette.ink&0xFFFFFF)|0x1F000000);
        for(int i=1;i<list.getChildCount();i++) {
            float y=list.getChildAt(i).getTop(); canvas.drawRect(capX+8*density,y-0.5f,capX+capWidth-8*density,y+0.5f,paint);
        }
        canvas.restoreToCount(saved);
    }
}
