package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.BitmapFactory;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import org.scholay.rimes.core.TypingStats;

/** Shows this session's typing figures in the key area as text or a picture. Nothing leaves it without a tap. */
final class TypingStatsPanel extends LinearLayout {
    interface Listener { void insert(String text); void close(); }
    private final Listener listener; private final TextView title,message,text; private final ImageView image; private final LinearLayout formats,actions;
    private final java.util.List<KeyButton> buttons=new java.util.ArrayList<>();
    private KeyboardTheme theme=KeyboardTheme.ALL[0]; private TypingStats.Figures figures; private byte[] png; private int format; private String product="";
    TypingStatsPanel(Context context,Listener listener) {
        super(context); this.listener=listener; setOrientation(VERTICAL); setClickable(true); setTag("keyboard.typingCard"); setPadding(dp(4),0,dp(4),dp(4));
        LinearLayout header=new LinearLayout(context); header.setGravity(Gravity.CENTER_VERTICAL); addView(header,new LayoutParams(-1,dp(36)));
        title=new TextView(context); title.setText("打字统计"); title.setTextSize(16); title.setPadding(dp(6),0,0,0); header.addView(title,new LayoutParams(0,-2,1));
        KeyButton close=new KeyButton(context); close.setText("完成"); close.font(15); close.plain(true); close.setContentDescription("关闭打字统计"); close.setOnClickListener(v -> listener.close()); header.addView(close,new LayoutParams(dp(56),-1)); buttons.add(close);
        formats=new LinearLayout(context); LayoutParams formatFrame=new LayoutParams(-1,dp(34)); formatFrame.bottomMargin=dp(6); addView(formats,formatFrame);
        String[] names={"方块文字","普通文字","图片"};
        for(int i=0;i<names.length;i++) { int index=i; KeyButton item=action(formats,names[i],() -> { format=index; refresh(); }); ((LayoutParams)item.getLayoutParams()).weight=1; item.getLayoutParams().width=0; }
        LinearLayout body=new LinearLayout(context); addView(body,new LayoutParams(-1,0,1));
        FrameLayout preview=new FrameLayout(context); body.addView(preview,new LayoutParams(0,-1,55));
        ScrollView scroll=new ScrollView(context); text=new TextView(context); text.setTextSize(12); text.setPadding(dp(6),dp(4),dp(6),dp(4)); scroll.addView(text); preview.addView(scroll,new FrameLayout.LayoutParams(-1,-1));
        image=new ImageView(context); image.setScaleType(ImageView.ScaleType.FIT_CENTER); image.setContentDescription("打字统计图片"); preview.addView(image,new FrameLayout.LayoutParams(-1,-1));
        ScrollView side=new ScrollView(context); LayoutParams sideFrame=new LayoutParams(0,-1,45); sideFrame.setMarginStart(dp(8)); body.addView(side,sideFrame);
        actions=new LinearLayout(context); actions.setOrientation(VERTICAL); side.addView(actions);
        message=new TextView(context); message.setTextSize(12); message.setPadding(dp(6),dp(4),dp(6),0); message.setMaxLines(2); message.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE); message.setTag("keyboard.typingCard.message"); addView(message,new LayoutParams(-1,-2));
    }
    void open(TypingStats.Figures figures) throws java.io.IOException {
        this.figures=figures; product=getContext().getString(R.string.app_name); png=TypingCard.render(figures,product,true);
        image.setImageBitmap(BitmapFactory.decodeByteArray(png,0,png.length)); message.setText(""); refresh();
    }
    void clear() { figures=null; png=null; image.setImageDrawable(null); text.setText(""); message.setText(""); }
    private String value() { return format==0?TypingStats.matrix(figures,product,true):TypingStats.sentence(figures,product,true); }
    private void refresh() {
        if(figures==null) return;
        boolean picture=format==2; image.setVisibility(picture?VISIBLE:GONE); ((View)text.getParent()).setVisibility(picture?GONE:VISIBLE);
        for(int i=0;i<formats.getChildCount();i++) formats.getChildAt(i).setSelected(i==format);
        for(int i=0;i<actions.getChildCount();i++) buttons.remove(actions.getChildAt(i)); actions.removeAllViews();
        if(picture) {
            if(TypingCard.gallery()) action(actions,"保存到相册",() -> perform("已保存到相册，可在聊天中选择这张图片",() -> TypingCard.saveToGallery(getContext(),png)));
            action(actions,"保存到首页",() -> perform("已保存，可在"+product+"首页查看和分享",() -> TypingCard.save(getContext(),png,figures)));
            action(actions,"复制图片",() -> perform("图片已复制",() -> { TypingCard.save(getContext(),png,figures); TypingCard.copyPicture(getContext()); }));
        } else {
            String value=value(); text.setText(value);
            action(actions,"追加到输入框",() -> listener.insert(value)); action(actions,"复制文字",() -> perform("文字已复制",() -> TypingCard.copyText(getContext(),value)));
        }
        for(int i=0;i<actions.getChildCount();i++) { LayoutParams frame=(LayoutParams)actions.getChildAt(i).getLayoutParams(); frame.width=-1; frame.height=dp(44); frame.bottomMargin=dp(6); }
        theme(theme);
    }
    private interface Work { void run() throws java.io.IOException; }
    private void perform(String done,Work work) {
        try { work.run(); message.setText(done); }
        catch(java.io.IOException | RuntimeException error) { message.setText(error.getMessage()==null?"操作未完成":error.getMessage()); }
    }
    void theme(KeyboardTheme theme) {
        this.theme=theme; KeyboardTheme.Palette palette=theme.palette(getContext()); setBackgroundColor(palette.background);
        for(TextView view:new TextView[]{title,message,text}) view.setTextColor(palette.ink);
        for(KeyButton button:buttons) button.theme(theme);
    }
    private KeyButton action(LinearLayout row,String label,Runnable action) {
        KeyButton button=new KeyButton(getContext()); button.setText(label); button.setContentDescription(label); button.font(14); button.shortcut(true);
        button.setOnClickListener(v -> action.run()); LayoutParams frame=new LayoutParams(-2,-1); if(row==formats && row.getChildCount()>0) frame.setMarginStart(dp(6)); row.addView(button,frame); buttons.add(button); return button;
    }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
