package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.TextView;
import org.scholay.rimes.core.TypingStats;

/** The kept card's five figures as tiles in the app's own colours, as on the iPhone's 首页. */
final class TypingMosaic extends LinearLayout {
    private static final int INK=0xFF0A2630,TEAL=0xFF30B0C7,TEAL_DARK=0xFF40C8E0,WARM=0xFFFFA84D;
    private final StringBuilder spoken=new StringBuilder();
    TypingMosaic(Context context,TypingStats.Figures figures,boolean chinese,boolean dark,int card,int ink) {
        super(context); setOrientation(VERTICAL);
        double none=Double.NaN; TypingStats.Figures f=figures==null?new TypingStats.Figures(0,none,none,none,none):figures;
        String total=figures==null?"—":f.characters<1_000_000_000?java.text.NumberFormat.getIntegerInstance().format(f.characters):TypingStats.number(f.characters,0);
        int teal=dark?TEAL_DARK:TEAL,deep=dark?0xFF12404F:0xFF0D2B36,pale=(teal&0xFFFFFF)|(dark?0x42000000:0x2E000000);
        LinearLayout first=row(false),second=row(true);
        tile(first,1,chinese?"总字数":"Characters",total,chinese?"字":"characters",40,teal,INK,true);
        tile(first,1,chinese?"平均速度":"Average",TypingStats.number(f.average,0),chinese?"字 / 分钟":"characters / min",40,deep,0xFFFFFFFF,false);
        tile(second,3,chinese?"峰值速度":"Peak",TypingStats.number(f.peak,0),chinese?"字 / 分钟":"characters / min",28,pale,ink,false);
        tile(second,3,chinese?"平均码长":"Keys / char",TypingStats.number(f.codeLength,2),chinese?"键 / 字":"keys / character",28,card,ink,false);
        tile(second,2,chinese?"击键频率":"Key rate",TypingStats.number(f.keysPerSecond,1),chinese?"键 / 秒":"keys / sec",28,WARM,INK,true);
    }
    String spoken() { return spoken.toString(); }
    /** At the largest text sizes every tile gets a line of its own. */
    private boolean stacked() { return getResources().getConfiguration().fontScale>1.5f; }
    private LinearLayout row(boolean below) {
        LinearLayout row=new LinearLayout(getContext()); row.setOrientation(stacked()?VERTICAL:HORIZONTAL); LayoutParams frame=new LayoutParams(-1,-2); if(below) frame.topMargin=dp(6); addView(row,frame); return row;
    }
    private void tile(LinearLayout row,float weight,String label,String value,String unit,int size,int fill,int text,boolean bright) {
        LinearLayout tile=new LinearLayout(getContext()); tile.setOrientation(VERTICAL); tile.setGravity(Gravity.CENTER_VERTICAL); tile.setPadding(dp(12),dp(9),dp(12),dp(9));
        GradientDrawable shape=new GradientDrawable(); shape.setColor(fill); shape.setCornerRadius(dp(18)); tile.setBackground(shape);
        tile.addView(line(label,12,text,bright?0.9f:0.78f,"sans-serif-medium"),new LayoutParams(-1,-2));
        TextView figure=line(value,size,text,value.equals("—")?0.3f:1,"sans-serif-rounded"); figure.setTypeface(Typeface.create("sans-serif-rounded",Typeface.BOLD)); figure.setFontFeatureSettings("tnum");
        // Long totals shrink inside their tile instead of being cut off.
        figure.setAutoSizeTextTypeUniformWithConfiguration(14,size,1,android.util.TypedValue.COMPLEX_UNIT_SP);
        tile.addView(figure,new LayoutParams(-1,Math.round(size*1.25f*getResources().getDisplayMetrics().scaledDensity)));
        tile.addView(line(unit,11,text,bright?0.85f:0.62f,"sans-serif-medium"),new LayoutParams(-1,-2));
        LayoutParams frame=stacked()?new LayoutParams(-1,-2):new LayoutParams(0,-1,weight);
        if(row.getChildCount()>0) { if(stacked()) frame.topMargin=dp(6); else frame.setMarginStart(dp(6)); } row.addView(tile,frame);
        if(!value.equals("—")) spoken.append(label).append(' ').append(value).append(' ').append(unit).append("，");
    }
    private TextView line(String value,int size,int color,float alpha,String family) {
        TextView view=new TextView(getContext()); view.setText(value); view.setTextSize(size); view.setTextColor(color); view.setAlpha(alpha); view.setSingleLine(true); view.setIncludeFontPadding(false);
        view.setTypeface(Typeface.create(family,Typeface.NORMAL)); view.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); view.setGravity(Gravity.CENTER_VERTICAL); return view;
    }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
