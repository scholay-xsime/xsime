package org.scholay.rimes.android;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import java.util.ArrayList;
import java.util.List;
import org.scholay.rimes.core.KeyboardLayout;
import org.scholay.rimes.core.KeyboardGeometry;
import org.scholay.rimes.core.CustomKeyboardLayout;
import org.scholay.rimes.core.OrdinaryKeyAlternates;

/** Measured geometry owns every key width. Candidate refreshes never rebuild the touch surface. */
final class KeyboardSurface extends ViewGroup {
    interface Handler {
        String label(KeyboardLayout.Key key);
        String description(KeyboardLayout.Key key);
        boolean enabled(KeyboardLayout.Key key);
        boolean selected(KeyboardLayout.Key key);
        void press(KeyboardLayout.Key key);
        /** Literal alternate text must bypass Rime's candidate-number shortcuts. */
        default void onAlternate(String text) {}
        /** Held repeats skip a busy interval; ordinary taps keep their serial ordering. */
        default boolean canRepeatDelete() { return true; }
        /** What a held delete, slid to the left and released, clears; null leaves the gesture out. */
        default DeleteRepeatTouch.ClearGesture clearGesture() { return null; }
        /** One mark of the nine-key list. */
        default void onMark(String mark) {}
        default boolean shiftLocked() { return false; }
        default void holdShift() {}
        default SpaceKeyTouch.Listener spaceGestures() { return null; }
    }
    private KeyboardLayout.Mode mode;
    private boolean chinese;
    private String symbolGesture="hold";
    private boolean numericGrid,wideSpace=true;
    private String keyStyle="flat";
    private int portraitHeight=100,landscapeHeight=100;
    private List<KeyboardLayout.Key> frames;
    /** Replaces the letter page; numbers, symbols and emoji keep their own pages. */
    private CustomKeyboardLayout custom;
    private final Handler handler;
    private KeyboardTheme theme=KeyboardTheme.ALL[0];
    private int themeUiMode=-1;
    private final List<DeleteRepeatTouch> deleteRepeats=new ArrayList<>();
    private final List<UpwardNumberTouch> alternates=new ArrayList<>();
    private final List<SpaceKeyTouch> spaces=new ArrayList<>();
    /** The scrolling marks of the nine-key layout, laid over its PUNCTUATION cap. */
    private NineKeyMarks marks;
    private final Paint hintPaint=new Paint(Paint.ANTI_ALIAS_FLAG);
    KeyboardSurface(Context context,Handler handler) { super(context); this.handler=handler; setLayoutDirection(LAYOUT_DIRECTION_LTR); }
    void applyPreferences(KeyboardSettings settings) {
        String gesture=settings.symbolGesture(); boolean grid=settings.numericGrid(), wide=settings.wideSpace();
        if(!gesture.equals(symbolGesture) || grid!=numericGrid || wide!=wideSpace) { cancelTouches(); mode=null; }
        symbolGesture=gesture; numericGrid=grid; wideSpace=wide;
        keyStyle=settings.keyStyle();
        portraitHeight=settings.heightPercent(false); landscapeHeight=settings.heightPercent(true);
        requestLayout();
    }
    void custom(CustomKeyboardLayout layout) { if(custom!=layout) { cancelTouches(); custom=layout; mode=null; requestLayout(); } }
    private List<KeyboardLayout.Key> keys(float width) {
        return usesCustom()?custom.keyboard(width,landscape()):KeyboardLayout.keys(width,landscape(),mode,chinese,numericGrid,wideSpace);
    }
    private boolean usesCustom() { return custom!=null && mode==KeyboardLayout.Mode.QWERTY; }
    private float naturalHeight(KeyboardLayout.Mode mode) { return custom!=null && mode==KeyboardLayout.Mode.QWERTY?custom.height(landscape()):KeyboardLayout.height(landscape()); }
    /** Asked before the page is drawn, so the window never resizes at the next touch. */
    float desiredHeight(KeyboardLayout.Mode mode) { return naturalHeight(mode)*(landscape()?landscapeHeight:portraitHeight)/100f; }
    void render(KeyboardLayout.Mode mode,KeyboardTheme theme) { render(mode,false,theme); }
    void render(KeyboardLayout.Mode mode,boolean chinese,KeyboardTheme theme) {
        // Letter-key alternates also depend on language; retire them when it changes.
        int uiMode=getResources().getConfiguration().uiMode;
        boolean rebuild=this.mode!=mode || this.chinese!=chinese;
        if(rebuild || this.theme!=theme || themeUiMode!=uiMode) cancelTouches();
        this.theme=theme;
        themeUiMode=uiMode;
        if(rebuild) {
            this.mode=mode; this.chinese=chinese; removeAllViews(); deleteRepeats.clear(); alternates.clear();
            spaces.clear(); marks=null; frames=keys(400);
            for(KeyboardLayout.Key key:frames) {
                KeyButton button=new KeyButton(getContext()); button.typingKey();
                button.setOnClickListener(v -> handler.press(key));
                if(key.action==KeyboardLayout.Action.SPACE && handler.spaceGestures()!=null) spaces.add(new SpaceKeyTouch(button,handler.spaceGestures()));
                if(key.action==KeyboardLayout.Action.SHIFT) button.setOnLongClickListener(v -> { handler.holdShift(); return true; });
                if(key.action==KeyboardLayout.Action.DELETE) deleteRepeats.add(new DeleteRepeatTouch(button,handler::canRepeatDelete,handler.clearGesture()));
                String alternate=alternateFor(key);
                if(alternate!=null) alternates.add(new UpwardNumberTouch(button,alternate,() -> handler.onAlternate(alternate),this::invalidate,"swipe".equals(symbolGesture)));
                addView(button);
                if(nineMarks(key)) button.setVisibility(INVISIBLE);
            }
            if(mode==KeyboardLayout.Mode.NINE_KEY) { marks=new NineKeyMarks(getContext(),handler::onMark); addView(marks); }
            requestLayout();
        }
        if(marks!=null) marks.render(theme,"legacy".equals(keyStyle));
        for(int i=0;i<frames.size();i++) {
            KeyboardLayout.Key key=frames.get(i); KeyButton button=(KeyButton)getChildAt(i);
            boolean system=theme.id.equals("apple"),letter=key.action==KeyboardLayout.Action.TEXT;
            boolean glyph=letter || key.action==KeyboardLayout.Action.PUNCTUATION && !key.text.isEmpty();
            boolean functional=!letter && key.action!=KeyboardLayout.Action.SPACE;
            button.appearance(functional,false,key.action==KeyboardLayout.Action.RETURN);
            button.classic("legacy".equals(keyStyle)); button.flat("flat".equals(keyStyle));
            button.setAlpha("flat".equals(keyStyle) && !functional?0.78f:1);
            int font=glyph?(mode==KeyboardLayout.Mode.NINE_KEY?20:mode==KeyboardLayout.Mode.NUMERIC || mode==KeyboardLayout.Mode.SYMBOLS?21:25)
                    :key.action==KeyboardLayout.Action.LANGUAGE?18:key.action==KeyboardLayout.Action.RESET?16:system?18:14;
            // Own layouts may have narrow function keys.
            if(usesCustom() && !letter && key.visualWidth<48) font=Math.min(font,14);
            button.fontStyle(false,font,!glyph && (!system || key.action==KeyboardLayout.Action.LANGUAGE));
            button.icon(key.action==KeyboardLayout.Action.SHIFT?(handler.shiftLocked()?KeyboardIcon.SHIFT_FILL:KeyboardIcon.SHIFT)
                    :key.action==KeyboardLayout.Action.DELETE?KeyboardIcon.DELETE:key.action==KeyboardLayout.Action.EMOJI && mode!=KeyboardLayout.Mode.EMOJI?KeyboardIcon.SMILE:key.action==KeyboardLayout.Action.BUFFER?KeyboardIcon.STACK_LAYERS:null);
            String label=handler.label(key); if(!android.text.TextUtils.equals(button.getText(),label)) button.setText(label);
            String description=handler.description(key);
            if(!android.text.TextUtils.equals(button.getContentDescription(),description)) button.setContentDescription(description);
            boolean enabled=handler.enabled(key);
            if(button.isEnabled() && !enabled && key.action==KeyboardLayout.Action.DELETE) cancelDeleteRepeats();
            if(button.isEnabled() && !enabled && alternateFor(key)!=null) cancelAlternates();
            button.setEnabled(enabled);
            button.setSelected(handler.selected(key)); button.theme(theme);
            if(key.action==KeyboardLayout.Action.SHIFT && android.os.Build.VERSION.SDK_INT>=30)
                button.setStateDescription(handler.shiftLocked()?"大写锁定":handler.selected(key)?"下一个字母大写":"小写");
        }
    }
    private static boolean nineMarks(KeyboardLayout.Key key) { return key.action==KeyboardLayout.Action.PUNCTUATION && key.text.isEmpty(); }
    private void cancelDeleteRepeats() {
        // Visibility callbacks can occur inside View's constructor, before field initialization.
        if(deleteRepeats!=null) for(DeleteRepeatTouch repeat:deleteRepeats) repeat.cancel();
    }
    private void cancelAlternates() {
        if(alternates!=null) for(UpwardNumberTouch swipe:alternates) swipe.cancel();
    }
    private void cancelTouches() {
        if(spaces!=null) for(SpaceKeyTouch space:spaces) space.cancel();
        cancelDeleteRepeats(); cancelAlternates();
        for(int i=0;i<getChildCount();i++) getChildAt(i).cancelLongPress();
    }
    @Override public boolean onInterceptTouchEvent(MotionEvent event) {
        if(event.getActionMasked()==MotionEvent.ACTION_POINTER_DOWN) {
            // Preserve overlapping ordinary native taps. Retire hold eligibility on
            // every sibling before ViewGroup splits this pointer into a new DOWN.
            // A hold which already won consumes the remainder without a release click.
            boolean consume=false;long stream=event.getDownTime();
            for(UpwardNumberTouch swipe:alternates) consume|=swipe.suppressForStream(stream);
            for(DeleteRepeatTouch repeat:deleteRepeats) consume|=repeat.suppressForStream(stream);
            if(consume) return true;
        }
        return super.onInterceptTouchEvent(event);
    }
    @Override public boolean onTouchEvent(MotionEvent event) { return true; }
    /** Keys never scroll. Android would otherwise wait 100 ms before it shows one as pressed,
     *  which is longer than most taps last. */
    @Override public boolean shouldDelayChildPressedState() { return false; }
    @Override public void onCancelPendingInputEvents() {
        super.onCancelPendingInputEvents(); cancelTouches();
    }
    @Override protected void onVisibilityChanged(View changedView,int visibility) {
        super.onVisibilityChanged(changedView,visibility);
        if(visibility!=VISIBLE) cancelTouches();
    }
    @Override protected void onWindowVisibilityChanged(int visibility) {
        super.onWindowVisibilityChanged(visibility);
        if(visibility!=VISIBLE) cancelTouches();
    }
    @Override protected void onDetachedFromWindow() {
        cancelTouches(); super.onDetachedFromWindow();
    }
    private String alternateFor(KeyboardLayout.Key key) {
        return !"off".equals(symbolGesture) && key.action==KeyboardLayout.Action.TEXT?OrdinaryKeyAlternates.text(mode,key.text,chinese):null;
    }
    @Override protected void dispatchDraw(Canvas canvas) {
        super.dispatchDraw(canvas);
        if(frames==null) return;
        float density=getResources().getDisplayMetrics().density;
        KeyboardTheme.Palette palette=theme.palette(getContext()); int swipeIndex=0;
        for(int i=0;i<frames.size();i++) {
            KeyboardLayout.Key key=frames.get(i); String alternate=alternateFor(key);
            if(alternate==null) continue;
            View button=getChildAt(i); UpwardNumberTouch swipe=alternates.get(swipeIndex++);
            hintPaint.setTextSize(Math.min(11,key.visualHeight*0.24f)*density);
            hintPaint.setColor(button.isPressed()?palette.accentInk:palette.ink);
            hintPaint.setAlpha(swipe.selected()?255:button.isEnabled()?140:56);
            float x=(key.visualX+key.visualWidth-4)*density-hintPaint.measureText(alternate);
            float baseline=(key.visualY+2)*density-hintPaint.ascent();
            canvas.drawText(alternate,x,baseline,hintPaint);
        }
    }
    private boolean landscape() { return getResources().getConfiguration().orientation==Configuration.ORIENTATION_LANDSCAPE; }
    @Override protected void onMeasure(int widthSpec,int heightSpec) {
        int width=MeasureSpec.getSize(widthSpec); float density=getResources().getDisplayMetrics().density;
        int height=Math.round(desiredHeight(mode)*density);
        setMeasuredDimension(width,resolveSize(height,heightSpec));
        if(mode==null) return;
        // The chosen height stretches the rows themselves; a smaller window shrinks them.
        frames=KeyboardGeometry.scale(keys(Math.max(1,width/density)),Math.min(getMeasuredHeight()/density,desiredHeight(mode))/naturalHeight(mode));
        for(int i=0;i<frames.size();i++) {
            KeyboardLayout.Key key=frames.get(i);
            int w=Math.round((key.x+key.width)*density)-Math.round(key.x*density);
            int h=Math.round((key.y+key.height)*density)-Math.round(key.y*density);
            getChildAt(i).measure(MeasureSpec.makeMeasureSpec(w,MeasureSpec.EXACTLY),MeasureSpec.makeMeasureSpec(h,MeasureSpec.EXACTLY));
            int x=Math.round(key.x*density),y=Math.round(key.y*density);
            int capX=Math.round(key.visualX*density),capY=Math.round(key.visualY*density);
            int capW=Math.round((key.visualX+key.visualWidth)*density)-capX;
            int capH=Math.round((key.visualY+key.visualHeight)*density)-capY;
            ((KeyButton)getChildAt(i)).capFrame((capX-x)/density,(capY-y)/density,capW/density,capH/density);
            if(marks!=null && nineMarks(key)) marks.measure(MeasureSpec.makeMeasureSpec(w,MeasureSpec.EXACTLY),MeasureSpec.makeMeasureSpec(capH,MeasureSpec.EXACTLY));
            if(marks!=null && nineMarks(key)) marks.cap(capX-x,capW);
        }
    }
    @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
        if(changed) cancelTouches();
        float density=getResources().getDisplayMetrics().density;
        if(frames==null) return;
        for(int i=0;i<frames.size();i++) {
            KeyboardLayout.Key key=frames.get(i); View child=getChildAt(i);
            int x=Math.round(key.x*density),y=Math.round(key.y*density);
            child.layout(x,y,x+child.getMeasuredWidth(),y+child.getMeasuredHeight());
            if(marks!=null && nineMarks(key)) { int top=Math.round(key.visualY*density); marks.layout(x,top,x+marks.getMeasuredWidth(),top+marks.getMeasuredHeight()); }
        }
    }
}
