package org.scholay.rimes.android;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

/** The look every settings page shares: colours, grouped rows, switches, segments and page frame. */
abstract class SettingsActivity extends Activity {
    /** The page being built; helpers append to it. */
    LinearLayout content;
    ScrollView currentScroll;
    /** Sideways swipes over the page, -1 or +1; set by pages with segments. */
    java.util.function.IntConsumer sideSwipe;
    int background,card,ink,secondary,accent,separator;

    static boolean chinese(android.content.Context context) {
        return context.getResources().getConfiguration().getLocales().get(0).getLanguage().equals("zh");
    }
    boolean chinese() { return chinese(this); }
    String t(String chinese,String english) { return chinese()?chinese:english; }
    boolean dark() { return (getResources().getConfiguration().uiMode&Configuration.UI_MODE_NIGHT_MASK)==Configuration.UI_MODE_NIGHT_YES; }
    void message(String value) { android.widget.Toast.makeText(this,value,android.widget.Toast.LENGTH_LONG).show(); }
    void message(Throwable error) { message(error.getMessage()==null?t("操作未完成","The action did not finish"):error.getMessage()); }

    /** Colours follow the system appearance on every render. */
    void beginPage(String tag) {
        boolean dark=dark();
        background=dark?0xFF000000:0xFFF2F2F7; card=dark?0xFF1C1C1E:0xFFFFFFFF;
        ink=dark?0xFFF5F5F7:0xFF111113; secondary=dark?0xFF9C9CA3:0xFF6B6B72;
        accent=dark?0xFF5AD3CE:0xFF008D89; separator=dark?0xFF38383A:0xFFE5E5EA;
        int style=dark?0:View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR;
        if(!dark && Build.VERSION.SDK_INT>=27) style|=View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
        getWindow().getDecorView().setSystemUiVisibility(style);
        sideSwipe=null; content=column(); content.setTag(tag);
        content.setPadding(dp(16),dp(8),dp(16),dp(24)); content.setFocusableInTouchMode(true);
    }
    void backRow(String destination,Runnable action) {
        LinearLayout back=new LinearLayout(this); back.setOrientation(LinearLayout.HORIZONTAL); back.setGravity(Gravity.CENTER_VERTICAL);
        back.addView(icon(KeyboardIcon.CHEVRON_LEFT,accent,20));
        TextView name=text(destination,17,accent,false); name.setPadding(dp(4),0,0,0); back.addView(name);
        back.setContentDescription(t("返回：","Back: ")+destination); back.setTag("settings.back"); back.setMinimumHeight(dp(48));
        clickable(back,action); content.addView(back);
    }
    void heading(String value,boolean root) {
        TextView title=text(value,root?32:24,ink,true); title.setPadding(0,dp(root?16:8),0,dp(root?12:4));
        if(Build.VERSION.SDK_INT>=28) title.setAccessibilityHeading(true); content.addView(title);
    }
    /** Shows the built page inside the safe area; a bottom bar steps aside while the keyboard is up. */
    void showPage(View bottomBar,int scrollTo) {
        ScrollView scroll=new ScrollView(this); currentScroll=scroll; scroll.setFillViewport(true); scroll.setVerticalScrollBarEnabled(false);
        // Long lines are hard to read on tablets and in landscape: keep one readable column.
        FrameLayout center=new SwipeFrame(this,sideSwipe); int wide=getResources().getDisplayMetrics().widthPixels,limit=dp(680);
        center.addView(content,new FrameLayout.LayoutParams(wide>limit?limit:-1,-2,Gravity.CENTER_HORIZONTAL));
        scroll.addView(center,new ScrollView.LayoutParams(-1,-2));
        LinearLayout frame=column(); frame.setBackgroundColor(background); frame.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        if(bottomBar!=null) frame.addView(bottomBar,new LinearLayout.LayoutParams(-1,-2));
        frame.setOnApplyWindowInsetsListener((view,insets) -> {
            if(Build.VERSION.SDK_INT>=30) {
                android.graphics.Insets safe=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout()|WindowInsets.Type.ime());
                view.setPadding(safe.left,safe.top,safe.right,safe.bottom);
                if(bottomBar!=null) bottomBar.setVisibility(insets.isVisible(WindowInsets.Type.ime())?View.GONE:View.VISIBLE);
            } else view.setPadding(insets.getSystemWindowInsetLeft(),insets.getSystemWindowInsetTop(),insets.getSystemWindowInsetRight(),insets.getSystemWindowInsetBottom());
            return insets;
        });
        setContentView(frame); content.requestFocus();
        if(scrollTo>0) scroll.post(() -> scroll.scrollTo(0,scrollTo));
    }
    LinearLayout group() { return group(null); }
    /** A tinted line of its own, for the one thing to do on a page. */
    TextView button(LinearLayout parent,String label,String tag,boolean prominent,Runnable action) {
        TextView view=text(label,16,prominent?(dark()?0xFF06201F:0xFFFFFFFF):accent,true); view.setGravity(Gravity.CENTER); view.setTag(tag);
        view.setMinHeight(dp(48)); view.setPadding(dp(16),dp(8),dp(16),dp(8)); view.setClipToOutline(true);
        view.setBackground(shape(prominent?accent:(accent&0x00FFFFFF)|0x1F000000,14)); clickable(view,action);
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.topMargin=dp(10); parent.addView(view,frame); return view;
    }
    /** Two-button question. Destructive choices always say what is lost. */
    void confirm(String title,String detail,String action,Runnable perform) {
        new android.app.AlertDialog.Builder(this).setTitle(title).setMessage(detail)
            .setNegativeButton(t("取消","Cancel"),null).setPositiveButton(action,(dialog,which) -> perform.run()).show();
    }
    interface Work { void run() throws Exception; }
    /** Runs what may refuse, and shows the reason. */
    void attempt(Work work) {
        try { work.run(); }
        catch(Exception error) { new android.app.AlertDialog.Builder(this).setMessage(error.getMessage()==null?t("操作未完成","The action did not finish"):error.getMessage()).setPositiveButton(t("好","OK"),null).show(); }
    }
    View space(int height) { View view=new View(this); view.setLayoutParams(new LinearLayout.LayoutParams(1,dp(height))); return view; }
    /** One of several short actions beside each other. */
    TextView tool(LinearLayout line,String label,String tag,boolean enabled,Runnable action) {
        TextView view=text(label,15,enabled?accent:secondary,false); view.setTag(tag); view.setGravity(Gravity.CENTER); view.setMinHeight(dp(48)); clickable(view,action); view.setEnabled(enabled); view.setAlpha(enabled?1:0.5f);
        line.addView(view,new LinearLayout.LayoutParams(0,-2,1)); return view;
    }
    void watch(EditText field,java.util.function.Consumer<String> changed) {
        field.addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s,int start,int count,int after) {} @Override public void onTextChanged(CharSequence s,int start,int before,int count) {}
            @Override public void afterTextChanged(android.text.Editable value) { changed.accept(value.toString()); }
        });
    }
    /** Back for pages with steps of their own, on every Android version. */
    @SuppressWarnings("NewApi") void onBack(Runnable action) {
        if(Build.VERSION.SDK_INT>=33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,action::run);
    }
    /** Some devices come without a file picker. */
    private void openDocument(android.content.Intent intent,int request) {
        try { startActivityForResult(intent,request); }
        catch(android.content.ActivityNotFoundException missing) { message(t("这台设备没有可以选择文件的应用","This device has no app for choosing files")); }
    }
    void chooseDocument(int request) { openDocument(new android.content.Intent(android.content.Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(android.content.Intent.CATEGORY_OPENABLE),request); }
    void createDocument(int request,String name) {
        openDocument(new android.content.Intent(android.content.Intent.ACTION_CREATE_DOCUMENT).setType("application/json").addCategory(android.content.Intent.CATEGORY_OPENABLE).putExtra(android.content.Intent.EXTRA_TITLE,name.replaceAll("[\\\\/:*?\"<>|]","-")+".json"),request);
    }
    String documentName(android.net.Uri uri) {
        try(android.database.Cursor cursor=getContentResolver().query(uri,new String[]{android.provider.OpenableColumns.DISPLAY_NAME},null,null,null)) { String name=cursor!=null && cursor.moveToFirst()?cursor.getString(0):null; return name==null?"":name; }
    }
    /** A private copy the caller deletes. Call it away from the main thread. */
    java.io.File copyDocument(android.net.Uri uri,long limit) throws java.io.IOException {
        java.io.File copy=java.io.File.createTempFile("document-",".import",getCacheDir());
        try(java.io.InputStream in=getContentResolver().openInputStream(uri);java.io.OutputStream out=new java.io.FileOutputStream(copy)) {
            if(in==null) throw new java.io.IOException(t("打不开这个文件","This file cannot be opened")); byte[] block=new byte[32768]; long size=0; int n;
            while((n=in.read(block))!=-1) { if((size+=n)>limit) throw new java.io.IOException(t("文件太大，不能超过 ","The file is larger than ")+(limit>>20)+" MB。"); out.write(block,0,n); }
            return copy;
        } catch(java.io.IOException | RuntimeException error) { copy.delete(); throw error; }
    }
    void writeDocument(android.net.Uri uri,String value) {
        try(java.io.OutputStream out=getContentResolver().openOutputStream(uri,"wt")) { if(out==null) throw new java.io.IOException(); out.write(value.getBytes(java.nio.charset.StandardCharsets.UTF_8)); runOnUiThread(() -> message(t("已导出","Exported"))); }
        catch(Exception error) { runOnUiThread(() -> message(t("没有写成，请换个位置再试","Could not write the file. Try another place"))); }
    }
    int dp(float value) { return Math.round(value*getResources().getDisplayMetrics().density); }
    LinearLayout column() {
        LinearLayout view=new LinearLayout(this); view.setOrientation(LinearLayout.VERTICAL); return view;
    }
    GradientDrawable shape(int color,float radius) {
        GradientDrawable value=new GradientDrawable(); value.setColor(color); value.setCornerRadius(dp(radius)); return value;
    }
    TextView text(String value,float size,int color,boolean bold) {
        TextView view=new TextView(this); view.setText(value); view.setTextSize(size); view.setTextColor(color);
        if(bold) view.setTypeface(Typeface.create("sans-serif",Typeface.BOLD)); return view;
    }
    LinearLayout group(String heading) {
        if(heading!=null) {
            TextView label=text(heading,13,secondary,false); label.setPadding(dp(16),dp(24),dp(16),dp(8));
            if(Build.VERSION.SDK_INT>=28) label.setAccessibilityHeading(true); content.addView(label);
        }
        LinearLayout group=column(); group.setBackground(shape(card,20)); group.setClipToOutline(true);
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); if(heading==null) frame.topMargin=dp(16);
        content.addView(group,frame); return group;
    }
    void divider(LinearLayout group) { divider(group,true); }
    /** @param icons the line begins where the words beside an icon do. */
    void divider(LinearLayout group,boolean icons) {
        if(group.getChildCount()==0) return;
        View line=new View(this); line.setBackgroundColor(separator);
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,Math.max(1,dp(0.5f)));
        frame.setMarginStart(dp(icons?56:16)); frame.setMarginEnd(dp(16)); group.addView(line,frame);
    }
    void clickable(View view,Runnable action) {
        view.setFocusable(true); view.setClickable(true);
        view.setForeground(new RippleDrawable(ColorStateList.valueOf(0x22888888),null,shape(0xFFFFFFFF,0)));
        view.setOnClickListener(v -> action.run());
        view.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host,android.view.accessibility.AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host,info); info.setClassName(android.widget.Button.class.getName());
            }
        });
    }
    ImageView icon(KeyboardIcon value,int tint,int size) {
        ImageView view=new ImageView(this); view.setImageDrawable(value.drawable(this)); view.setImageTintList(ColorStateList.valueOf(tint));
        if((value==KeyboardIcon.CHEVRON_LEFT || value==KeyboardIcon.CHEVRON_RIGHT) && getResources().getConfiguration().getLayoutDirection()==View.LAYOUT_DIRECTION_RTL) view.setScaleX(-1);
        view.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); view.setLayoutParams(new LinearLayout.LayoutParams(dp(size),dp(size))); return view;
    }
    LinearLayout row(LinearLayout group,KeyboardIcon image,String label,String detail,String value,String tag,Runnable action) {
        divider(group,image!=null); LinearLayout row=new LinearLayout(this); row.setOrientation(LinearLayout.HORIZONTAL); row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(56)); row.setPadding(dp(16),dp(12),dp(16),dp(12)); row.setTag(tag);
        if(image!=null) { ImageView symbol=icon(image,accent,24); ((LinearLayout.LayoutParams)symbol.getLayoutParams()).setMarginEnd(dp(16)); row.addView(symbol); }
        LinearLayout labels=column(); labels.addView(text(label,17,ink,false));
        if(detail!=null) { TextView caption=text(detail,13,secondary,false); caption.setPadding(0,dp(4),0,0); labels.addView(caption); }
        row.addView(labels,new LinearLayout.LayoutParams(0,-2,1));
        if(value!=null) { TextView trailing=text(value,15,accent,false); trailing.setPadding(dp(8),0,dp(6),0); trailing.setMaxWidth(dp(130)); row.addView(trailing); }
        if(action!=null) { row.addView(icon(KeyboardIcon.CHEVRON_RIGHT,secondary,16)); clickable(row,action); }
        row.setContentDescription(label+(detail==null?"":", "+detail)+(value==null?"":", "+value));
        group.addView(row,new LinearLayout.LayoutParams(-1,-2)); return row;
    }
    void note(String value) {
        TextView view=text(value,13,secondary,false); view.setLineSpacing(dp(3),1); view.setPadding(dp(16),dp(8),dp(16),0); content.addView(view);
    }
    void paragraph(LinearLayout group,String value) {
        TextView view=text(value,16,ink,false); view.setLineSpacing(dp(4),1); view.setPadding(dp(16),dp(16),dp(16),dp(16)); group.addView(view);
    }
    void choice(LinearLayout group,String label,String detail,String tag,boolean selected,Runnable action) {
        LinearLayout row=row(group,null,label,detail,null,tag,null); clickable(row,action); row.setSelected(selected);
        row.setContentDescription(label+(selected?t("，已选择",", selected"):"")+(detail==null?"":", "+detail));
        if(selected) row.addView(icon(KeyboardIcon.CHECK,accent,20));
    }
    void galleryCard(LinearLayout line,KeyboardIcon image,String label,String detail,String tag,boolean selected,Runnable action) {
        LinearLayout tile=column(); tile.setTag(tag); tile.setMinimumHeight(dp(154)); tile.setPadding(dp(16),dp(16),dp(16),dp(16));
        GradientDrawable background=shape(card,20); background.setStroke(dp(selected?2:1),selected?accent:separator);
        tile.setBackground(background); tile.setClipToOutline(true); tile.setSelected(selected);
        LinearLayout top=new LinearLayout(this); top.setGravity(Gravity.CENTER_VERTICAL);
        top.addView(icon(image,selected?accent:secondary,28));
        View spacer=new View(this); top.addView(spacer,new LinearLayout.LayoutParams(0,1,1));
        top.addView(icon(selected?KeyboardIcon.CHECK:KeyboardIcon.CHEVRON_RIGHT,selected?accent:secondary,18));
        tile.addView(top); TextView title=text(label,17,ink,true); title.setPadding(0,dp(12),0,dp(5)); tile.addView(title);
        tile.addView(text(detail,12,secondary,false));
        tile.setContentDescription(label+(selected?t("，已选择",", selected"):"")+", "+detail); clickable(tile,action);
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-1,1); frame.setMarginStart(line.getChildCount()==0?0:dp(10)); line.addView(tile,frame);
    }
    void segments(LinearLayout parent,String[] ids,String[] labels,String selected,String prefix,java.util.function.Consumer<String> action) {
        LinearLayout bar=new LinearLayout(this); bar.setOrientation(LinearLayout.HORIZONTAL); bar.setPadding(dp(3),dp(3),dp(3),dp(3)); bar.setBackground(shape(separator,9));
        for(int i=0;i<ids.length;i++) {
            String id=ids[i]; boolean active=id.equals(selected); TextView button=text(labels[i],14,active?ink:secondary,active);
            button.setTag(prefix+id); button.setGravity(Gravity.CENTER); button.setMinHeight(dp(44)); button.setPadding(dp(4),dp(4),dp(4),dp(4));
            button.setBackground(shape(active?card:android.graphics.Color.TRANSPARENT,7)); button.setSelected(active);
            button.setContentDescription(labels[i]+(active?t("，已选择",", selected"):"")); clickable(button,() -> action.accept(id));
            bar.addView(button,new LinearLayout.LayoutParams(0,-2,1));
        }
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.setMargins(dp(16),dp(12),dp(16),dp(12)); parent.addView(bar,frame);
    }
    void toggle(LinearLayout group,String label,String tag,boolean checked,java.util.function.Consumer<Boolean> save) {
        divider(group); Switch toggle=new Switch(this); toggle.setText(label); toggle.setTextSize(17); toggle.setTextColor(ink); toggle.setPadding(dp(16),dp(12),dp(16),dp(12));
        toggle.setMinHeight(dp(52)); toggle.setTag(tag); toggle.setChecked(checked);
        toggle.setThumbTintList(new ColorStateList(new int[][]{{android.R.attr.state_checked},{}},new int[]{accent,secondary}));
        toggle.setOnCheckedChangeListener((button,value) -> save.accept(value)); group.addView(toggle,new LinearLayout.LayoutParams(-1,-2));
    }
    EditText aiField(LinearLayout group,String label,String value,String tag,boolean secret) {
        TextView title=text(label,14,secondary,false); title.setPadding(dp(16),dp(12),dp(16),0); group.addView(title);
        EditText field=new EditText(this); field.setTag(tag); field.setContentDescription(label); field.setTextSize(16); field.setTextColor(ink); field.setHintTextColor(secondary);
        field.setSingleLine(true); field.setSaveEnabled(false); field.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS);
        field.setInputType(InputType.TYPE_CLASS_TEXT|(secret?InputType.TYPE_TEXT_VARIATION_PASSWORD:InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS));
        field.setImeOptions(EditorInfo.IME_ACTION_DONE|EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
        if(secret) field.setTransformationMethod(android.text.method.PasswordTransformationMethod.getInstance());
        field.setText(value); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,dp(52)); frame.setMargins(dp(16),0,dp(16),dp(4)); group.addView(field,frame); return field;
    }
    /** Lets taps and vertical scrolling pass and claims only clearly sideways movement. */
    private static final class SwipeFrame extends FrameLayout {
        private final java.util.function.IntConsumer action; private final int slop; private float x,y; private boolean claimed;
        SwipeFrame(android.content.Context context,java.util.function.IntConsumer action) {
            super(context); this.action=action; slop=android.view.ViewConfiguration.get(context).getScaledTouchSlop();
        }
        @Override public boolean onInterceptTouchEvent(android.view.MotionEvent event) {
            if(action==null) return false;
            if(event.getActionMasked()==android.view.MotionEvent.ACTION_DOWN) { x=event.getX(); y=event.getY(); claimed=false; }
            else if(event.getActionMasked()==android.view.MotionEvent.ACTION_MOVE) {
                float dx=Math.abs(event.getX()-x),dy=Math.abs(event.getY()-y);
                if(dx>slop*2 && dx>dy*2) { claimed=true; getParent().requestDisallowInterceptTouchEvent(true); return true; }
            }
            return false;
        }
        @Override public boolean onTouchEvent(android.view.MotionEvent event) {
            if(action==null) return false;
            if(event.getActionMasked()==android.view.MotionEvent.ACTION_MOVE && !claimed) onInterceptTouchEvent(event);
            if(event.getActionMasked()==android.view.MotionEvent.ACTION_UP && claimed) { float dx=event.getX()-x; claimed=false; if(Math.abs(dx)>slop*5) action.accept(dx<0?1:-1); }
            return true;
        }
    }
}
