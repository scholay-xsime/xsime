package org.scholay.rimes.android;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import java.util.ArrayList;
import java.util.List;

/** Main-thread view contract of the four entries and of a panel's ribbon. What they open is checked with the real service. */
final class KeyboardEntriesContract {
    private int checks;
    private void check(boolean value,String message) { checks++; if(!value) throw new AssertionError(message); }
    static int run(Context context) {
        if(Looper.myLooper()!=Looper.getMainLooper()) throw new IllegalStateException("Entry views require main");
        KeyboardEntriesContract test=new KeyboardEntriesContract();
        for(boolean dark:new boolean[]{false,true}) {
            Configuration night=new Configuration(context.getResources().getConfiguration());
            night.uiMode=night.uiMode&~Configuration.UI_MODE_NIGHT_MASK|(dark?Configuration.UI_MODE_NIGHT_YES:Configuration.UI_MODE_NIGHT_NO);
            Context themed=context.createConfigurationContext(night); test.entries(themed); test.ribbon(themed);
        }
        return test.checks;
    }
    private void entries(Context context) {
        List<String> taps=new ArrayList<>(),holds=new ArrayList<>();
        KeyboardEntryBar bar=new KeyboardEntryBar(context,new KeyboardEntryBar.Listener() {
            public void onEntryTap(KeyboardEntryBar.Entry entry) { taps.add(entry.id); }
            public void onEntryHold(KeyboardEntryBar.Entry entry) { holds.add(entry.id); }
        });
        float density=context.getResources().getDisplayMetrics().density; int width=Math.round(352*density),height=Math.round(32*density);
        FrameLayout parent=fixture(context,bar,width,height);
        String[] ids={"keyboard","buffer","capsule","mailbox"}; int[] titles={R.string.entry_keyboard,R.string.entry_buffer,R.string.entry_capsule,R.string.entry_mailbox};
        check(bar.getChildCount()==4,"four entries, and nothing else in the row");
        for(KeyboardTheme theme:new KeyboardTheme[]{KeyboardTheme.ALL[0],KeyboardTheme.ALL[KeyboardTheme.ALL.length-1]}) for(KeyboardEntryBar.Entry selected:KeyboardEntryBar.Entry.ALL) {
            bar.render(theme,selected,true,true,0); layout(parent,width,height); int on=0,left=-1;
            for(int i=0;i<4;i++) {
                KeyButton key=(KeyButton)bar.getChildAt(i);
                check(("keyboard.entry."+ids[i]).equals(key.getTag()) && context.getString(titles[i]).contentEquals(key.getText()),"entry "+i+" is "+ids[i]+", in the agreed order");
                check(context.getString(titles[i]).contentEquals(key.getContentDescription()) && key.isEnabled() && key.isClickable() && key.isLongClickable(),"entry "+ids[i]+" is a native button with its name");
                check(key.getLeft()>left && key.getWidth()>=Math.round(64*density) && key.getHeight()==height,"entry "+ids[i]+" has room for a finger"); left=key.getRight();
                if(key.isSelected()) { on++; check(i==selected.ordinal(),"the selected entry is the one the service named"); }
            }
            check(on==1,"exactly one entry is selected");
            check(differs(parent,width,height,bar,theme,selected),"the selected entry is painted differently");
        }
        // Tap and hold are told to the service, once each.
        for(int i=0;i<4;i++) { bar.getChildAt(i).performClick(); bar.getChildAt(i).performLongClick(); }
        check(taps.equals(java.util.Arrays.asList(ids)) && holds.equals(java.util.Arrays.asList(ids)),"each entry reports its tap and its hold");
        // A field without a Buffer: only 键盘 answers.
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,false,0); taps.clear(); holds.clear();
        for(int i=0;i<4;i++) { check(bar.getChildAt(i).isEnabled()==(i==0),"a private field leaves only 键盘"); bar.getChildAt(i).performClick(); bar.getChildAt(i).performLongClick(); }
        check(taps.equals(java.util.Collections.singletonList("keyboard")) && holds.equals(java.util.Collections.singletonList("keyboard")),"a disabled entry does nothing");
        // The Buffer may be denied while the panels are not, and the other way round.
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,true,false,0);
        check(bar.button(KeyboardEntryBar.Entry.BUFFER).isEnabled() && !bar.button(KeyboardEntryBar.Entry.CAPSULE).isEnabled() && !bar.button(KeyboardEntryBar.Entry.MAILBOX).isEnabled(),"胶囊 and 信箱 wait while the Buffer may open");
        // Unread texts: a dot, and words for TalkBack.
        KeyButton mailbox=bar.button(KeyboardEntryBar.Entry.MAILBOX); String name=context.getString(R.string.entry_mailbox);
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,true,true,0); layout(parent,width,height); Bitmap quiet=picture(parent,width,height);
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,true,true,3); layout(parent,width,height); Bitmap marked=picture(parent,width,height);
        check(context.getString(R.string.entry_mailbox_unread,name,3).contentEquals(mailbox.getContentDescription()),"unread texts are counted for TalkBack");
        int changed=0,outside=0; for(int y=0;y<height;y++) for(int x=0;x<width;x++) if(quiet.getPixel(x,y)!=marked.getPixel(x,y)) { changed++; if(x<mailbox.getLeft() || y>height/2) outside++; }
        check(changed>0 && outside==0,"the dot is drawn in the corner of 信箱 and nowhere else"); quiet.recycle(); marked.recycle();
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,true,true,0); check(name.contentEquals(mailbox.getContentDescription()),"read texts take the dot away");
    }
    /** The selected 键盘 carries the gear; no other state of the row looks like it. */
    private boolean differs(FrameLayout parent,int width,int height,KeyboardEntryBar bar,KeyboardTheme theme,KeyboardEntryBar.Entry selected) {
        Bitmap now=picture(parent,width,height); KeyboardEntryBar.Entry other=KeyboardEntryBar.Entry.ALL[(selected.ordinal()+1)%4];
        bar.render(theme,other,true,true,0); layout(parent,width,height); Bitmap then=picture(parent,width,height);
        View key=bar.button(selected); int changed=0; for(int y=key.getTop();y<key.getBottom();y++) for(int x=key.getLeft();x<key.getRight();x++) if(now.getPixel(x,y)!=then.getPixel(x,y)) changed++;
        now.recycle(); then.recycle(); return changed>0;
    }
    private void ribbon(Context context) {
        float density=context.getResources().getDisplayMetrics().density; List<String> chosen=new ArrayList<>();
        for(boolean low:new boolean[]{false,true}) {
            int width=Math.round((low?640:360)*density),height=Math.round((low?143:206)*density);
            KeyboardRibbon ribbon=new KeyboardRibbon(context,"keyboard.test",low); FrameLayout parent=fixture(context,ribbon,width,height); chosen.clear();
            KeyButton first=ribbon.item("one",KeyboardIcon.INBOX,"收件",() -> chosen.add("one")),second=ribbon.item("two",KeyboardIcon.COMPUTER,"电脑",() -> chosen.add("two"));
            View page=ribbon.page(new View(context)); KeyButton gear=ribbon.settings("设置",() -> chosen.add("settings"));
            ribbon.render(KeyboardTheme.ALL[0],"two"); layout(parent,width,height);
            check(first.getWidth()==Math.round(KeyboardRibbon.COLUMN_DP*density) && second.getWidth()==first.getWidth() && gear.getWidth()==first.getWidth(),"the column is 44 dp wide");
            check(left(page,ribbon)>=first.getWidth() && page.getWidth()>=width-Math.round((KeyboardRibbon.COLUMN_DP+4)*density)-1 && page.getHeight()==height,"the content has the rest, at full height");
            check(!first.isSelected() && second.isSelected() && !gear.isSelected(),"one item of the column is selected");
            check("收件".contentEquals(first.getContentDescription()) && "电脑".contentEquals(second.getContentDescription()) && "设置".contentEquals(gear.getContentDescription()),"every icon has words for TalkBack");
            check("keyboard.test.item.one".equals(first.getTag()) && "keyboard.test.settings".equals(gear.getTag()),"items can be found by what they are");
            check(top(second,ribbon)>top(first,ribbon) && top(gear,ribbon)+gear.getHeight()==height && top(gear,ribbon)>top(second,ribbon)+second.getHeight()-1,"items run down from the top; the gear is pinned at the bottom");
            check(first.getHeight()>=Math.round(30*density),"an item can be hit");
            first.performClick(); second.performClick(); gear.performClick(); check(chosen.equals(java.util.Arrays.asList("one","two","settings")),"each tap reports its item");
            // More items than fit: the column scrolls and the gear stays where it is.
            for(int i=0;i<8;i++) ribbon.item("more"+i,KeyboardIcon.PLUS,"更多 "+i,() -> {});
            ribbon.render(KeyboardTheme.ALL[0],"more7"); layout(parent,width,height);
            check(top(gear,ribbon)+gear.getHeight()==height && ribbon.ids().size()==10,"a long column leaves the gear in place");
            ribbon.clearItems(); check(ribbon.ids().isEmpty(),"a column of the user's own items can be drawn again");
            boolean twice=false; try { ribbon.settings("设置",() -> {}); } catch(IllegalStateException expected) { twice=true; } check(twice,"a host has one settings entry");
        }
    }
    private static int left(View view,View root) { int x=0; for(View v=view;v!=root;v=(View)v.getParent()) x+=v.getLeft(); return x; }
    private static int top(View view,View root) { int y=0; for(View v=view;v!=root;v=(View)v.getParent()) y+=v.getTop()-(v.getParent() instanceof View?((View)v.getParent()).getScrollY():0); return y; }
    private static Bitmap picture(FrameLayout parent,int width,int height) { Bitmap bitmap=Bitmap.createBitmap(width,height,Bitmap.Config.ARGB_8888); parent.draw(new Canvas(bitmap)); return bitmap; }
    private static FrameLayout fixture(Context context,View child,int width,int height) {
        FrameLayout parent=new FrameLayout(context); parent.setLayoutParams(new ViewGroup.LayoutParams(width,height));
        parent.addView(child,new FrameLayout.LayoutParams(-1,-1)); return parent;
    }
    private static void layout(FrameLayout parent,int width,int height) {
        parent.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),View.MeasureSpec.makeMeasureSpec(height,View.MeasureSpec.EXACTLY)); parent.layout(0,0,width,height);
    }
}
