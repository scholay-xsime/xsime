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
            Context themed=context.createConfigurationContext(night); test.entries(themed); test.ribbon(themed); test.notes(themed);
        }
        return test.checks;
    }
    private void entries(Context context) {
        List<String> taps=new ArrayList<>(),holds=new ArrayList<>();
        KeyboardEntryBar bar=new KeyboardEntryBar(context,new KeyboardEntryBar.Listener() {
            public void onEntryTap(KeyboardEntryBar.Entry entry) { taps.add(entry.id); }
            public void onEntryHold(KeyboardEntryBar.Entry entry) { holds.add(entry.id); }
        });
        float density=context.getResources().getDisplayMetrics().density; int height=Math.round(32*density);
        String[] ids={"buffer","keyboard","capsule","mailbox"}; int[] titles={R.string.entry_buffer,R.string.entry_keyboard,R.string.entry_capsule,R.string.entry_mailbox};
        KeyboardEntryBar.Entry[] order={KeyboardEntryBar.Entry.BUFFER,KeyboardEntryBar.Entry.KEYBOARD,KeyboardEntryBar.Entry.CAPSULE,KeyboardEntryBar.Entry.MAILBOX};
        // The switch of the Buffer, and apart from it one track with the three places.
        check(bar.getChildCount()==3 && bar.getChildAt(0)==bar.button(KeyboardEntryBar.Entry.BUFFER) && "keyboard.entries.divider".equals(bar.findViewWithTag("keyboard.entries.divider").getTag()) && bar.getChildAt(2)==bar.findViewWithTag("keyboard.entries.places") && ((ViewGroup)bar.getChildAt(2)).getChildCount()==3,"the switch of the Buffer, a divider, then the three places in one track");
        // 352 dp is a 360 dp phone, 310 dp one of 320 dp: every name stays whole.
        for(int wide:new int[]{352,310}) {
            int width=Math.round(wide*density); FrameLayout parent=fixture(context,bar,width,height);
            for(KeyboardTheme theme:new KeyboardTheme[]{KeyboardTheme.ALL[0],KeyboardTheme.ALL[KeyboardTheme.ALL.length-1]}) for(KeyboardEntryBar.Entry place:KeyboardEntryBar.Entry.PLACES) for(boolean buffer:new boolean[]{false,true}) {
                bar.render(theme,place,buffer,null,true,true,0); layout(parent,width,height); int on=0,left=-1; View track=bar.getChildAt(2);
                for(int i=0;i<4;i++) {
                    KeyButton key=bar.button(order[i]); int x=i==0?key.getLeft():track.getLeft()+key.getLeft();
                    check(("keyboard.entry."+ids[i]).equals(key.getTag()) && context.getString(titles[i]).contentEquals(key.getText()),"entry "+i+" is "+ids[i]+", in the agreed order");
                    check(String.valueOf(key.getContentDescription()).startsWith(context.getString(titles[i])) && key.isEnabled() && key.isClickable() && key.isLongClickable(),"entry "+ids[i]+" is a native button with its name");
                    check(x>=left && key.getWidth()>=Math.round(64*density) && key.getHeight()==height,"entry "+ids[i]+" has room for a finger at "+wide+" dp"); left=x+key.getWidth();
                    check(key.getLayout()==null || key.getLayout().getEllipsisCount(0)==0,"the name of "+ids[i]+" is not cut at "+wide+" dp");
                    if(i>0 && key.isSelected()) { on++; check(order[i]==place,"the selected place is the one the service named"); }
                }
                check(on==1 && bar.button(KeyboardEntryBar.Entry.BUFFER).isSelected()==buffer,"exactly one place is selected, and the switch says whether the Buffer is on");
                check(track.getLeft()-bar.button(KeyboardEntryBar.Entry.BUFFER).getRight()>=Math.round(8*density),"the switch stands apart from the places");
                View line=bar.findViewWithTag("keyboard.entries.divider"); check(line.getWidth()>=1 && line.getWidth()<=Math.round(1.5f*density) && line.getLeft()>bar.button(KeyboardEntryBar.Entry.BUFFER).getRight() && line.getRight()<track.getLeft() && line.getHeight()<height,"a thin divider stands between the switch and the places");
                if(wide==352) check(capsule(parent,width,height,bar.button(KeyboardEntryBar.Entry.BUFFER),buffer,theme.palette(context)),"the switch is a capsule: an outline while off, filled while on");
                String said=String.valueOf(bar.button(KeyboardEntryBar.Entry.BUFFER).getContentDescription());
                check(said.endsWith(context.getString(buffer?R.string.entry_buffer_on:R.string.entry_buffer_off)),"TalkBack hears whether the Buffer is on");
                if(wide==352) {
                    check(differs(parent,width,height,bar,theme,place,buffer,bar.button(place),place==KeyboardEntryBar.Entry.KEYBOARD?KeyboardEntryBar.Entry.CAPSULE:KeyboardEntryBar.Entry.KEYBOARD,buffer),"the selected place is painted differently");
                    check(differs(parent,width,height,bar,theme,place,buffer,bar.button(KeyboardEntryBar.Entry.BUFFER),place,!buffer),"the switch is painted differently on and off");
                    check(!differs(parent,width,height,bar,theme,place,buffer,bar.getChildAt(2),place,!buffer),"the switch changes nothing in the places");
                }
            }
            parent.removeAllViews();
        }
        // On, the switch shows the tool in use; off, and for the plain Buffer, its own picture.
        { int width=Math.round(352*density); FrameLayout parent=fixture(context,bar,width,height); KeyboardTheme theme=KeyboardTheme.ALL[0]; View key=bar.button(KeyboardEntryBar.Entry.BUFFER);
          bar.render(theme,KeyboardEntryBar.Entry.KEYBOARD,true,null,true,true,0); layout(parent,width,height); Bitmap plain=picture(parent,width,height);
          bar.render(theme,KeyboardEntryBar.Entry.KEYBOARD,true,KeyboardIcon.TRANSLATE,true,true,0); layout(parent,width,height); Bitmap tool=picture(parent,width,height);
          int changed=0,outside=0; for(int y=0;y<height;y++) for(int x=0;x<width;x++) if(plain.getPixel(x,y)!=tool.getPixel(x,y)) { changed++; if(x>=key.getRight()) outside++; }
          check(changed>0 && outside==0,"the switch shows the tool in use, and nothing else changes for it"); plain.recycle();
          bar.render(theme,KeyboardEntryBar.Entry.KEYBOARD,false,KeyboardIcon.TRANSLATE,true,true,0); layout(parent,width,height); Bitmap offTool=picture(parent,width,height);
          bar.render(theme,KeyboardEntryBar.Entry.KEYBOARD,false,null,true,true,0); layout(parent,width,height); Bitmap off=picture(parent,width,height);
          check(off.sameAs(offTool),"switched off it shows the Buffer's own picture whatever the tool"); tool.recycle(); off.recycle(); offTool.recycle(); parent.removeAllViews(); }
        try { bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.BUFFER,true,null,true,true,0); check(false,"the Buffer is not a place"); } catch(IllegalArgumentException expected) { check(true,"the Buffer is not a place"); }
        int width=Math.round(352*density); FrameLayout parent=fixture(context,bar,width,height);
        // Tap and hold are told to the service, once each.
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,true,true,0);
        for(int i=0;i<4;i++) { bar.button(order[i]).performClick(); bar.button(order[i]).performLongClick(); }
        check(taps.equals(java.util.Arrays.asList(ids)) && holds.equals(java.util.Arrays.asList(ids)),"each entry reports its tap and its hold");
        // A field without a Buffer: only 键盘 answers.
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,false,false,0); taps.clear(); holds.clear();
        for(int i=0;i<4;i++) { check(bar.button(order[i]).isEnabled()==(i==1),"a private field leaves only 键盘"); bar.button(order[i]).performClick(); bar.button(order[i]).performLongClick(); }
        check(taps.equals(java.util.Collections.singletonList("keyboard")) && holds.equals(java.util.Collections.singletonList("keyboard")),"a disabled entry does nothing");
        // The Buffer may be denied while the panels are not, and the other way round.
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,true,false,0);
        check(bar.button(KeyboardEntryBar.Entry.BUFFER).isEnabled() && !bar.button(KeyboardEntryBar.Entry.CAPSULE).isEnabled() && !bar.button(KeyboardEntryBar.Entry.MAILBOX).isEnabled(),"胶囊 and 信箱 wait while the Buffer may open");
        // Unread texts: a dot, and words for TalkBack.
        KeyButton mailbox=bar.button(KeyboardEntryBar.Entry.MAILBOX); String name=context.getString(R.string.entry_mailbox); int from=bar.getChildAt(2).getLeft()+mailbox.getLeft();
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,true,true,0); layout(parent,width,height); Bitmap quiet=picture(parent,width,height);
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,true,true,3); layout(parent,width,height); Bitmap marked=picture(parent,width,height);
        check(context.getString(R.string.entry_mailbox_unread,name,3).contentEquals(mailbox.getContentDescription()),"unread texts are counted for TalkBack");
        int changed=0,outside=0; for(int y=0;y<height;y++) for(int x=0;x<width;x++) if(quiet.getPixel(x,y)!=marked.getPixel(x,y)) { changed++; if(x<from || y>height/2) outside++; }
        check(changed>0 && outside==0,"the dot is drawn in the corner of 信箱 and nowhere else"); quiet.recycle(); marked.recycle();
        bar.render(KeyboardTheme.ALL[0],KeyboardEntryBar.Entry.KEYBOARD,false,null,true,true,0); check(name.contentEquals(mailbox.getContentDescription()),"read texts take the dot away");
    }
    /** The corners of a capsule are empty, its inside is filled only while on, and off it has a line at its edge. */
    private boolean capsule(FrameLayout parent,int width,int height,View button,boolean on,KeyboardTheme.Palette palette) {
        Bitmap now=picture(parent,width,height); int left=button.getLeft(),top=button.getTop(),right=button.getRight()-1,bottom=button.getBottom()-1,middle=(top+bottom)/2;
        int corner=now.getPixel(left+1,top+1),inside=now.getPixel(left+button.getHeight()/2,top+Math.round(4*parent.getResources().getDisplayMetrics().density)),edge=now.getPixel(left,middle)|now.getPixel(left+1,middle)|now.getPixel(left+2,middle)|now.getPixel(left+3,middle),other=now.getPixel(right-1,bottom-1);
        // Inside, away from the icon and the name: the fill while on, nothing while off.
        // The fixture has no background: what is not drawn stays empty.
        boolean round=corner==0 && other==0,filled=inside!=0,line=edge!=0;
        now.recycle(); return round && line && filled==on;
    }
    /** Whether the pixels of one part of the row change between two states of it. The row is left in the first. */
    private boolean differs(FrameLayout parent,int width,int height,KeyboardEntryBar bar,KeyboardTheme theme,KeyboardEntryBar.Entry place,boolean buffer,View part,KeyboardEntryBar.Entry otherPlace,boolean otherBuffer) {
        Bitmap now=picture(parent,width,height);
        bar.render(theme,otherPlace,otherBuffer,null,true,true,0); layout(parent,width,height); Bitmap then=picture(parent,width,height);
        int[] at=new int[2]; int x0=part.getLeft(),y0=part.getTop(); for(View up=(View)part.getParent();up!=bar && up!=null;up=(View)up.getParent()) { x0+=up.getLeft(); y0+=up.getTop(); }
        int changed=0; for(int y=y0;y<y0+part.getHeight();y++) for(int x=x0;x<x0+part.getWidth();x++) if(now.getPixel(x,y)!=then.getPixel(x,y)) changed++;
        now.recycle(); then.recycle(); bar.render(theme,place,buffer,null,true,true,0); layout(parent,width,height); return changed>0;
    }
    private void ribbon(Context context) {
        float density=context.getResources().getDisplayMetrics().density; List<String> chosen=new ArrayList<>();
        for(boolean low:new boolean[]{false,true}) {
            int width=Math.round((low?640:360)*density),height=Math.round((low?143:206)*density);
            KeyboardRibbon ribbon=new KeyboardRibbon(context,"keyboard.test",low,44); FrameLayout parent=fixture(context,ribbon,width,height); chosen.clear();
            KeyButton first=ribbon.item("one",KeyboardIcon.INBOX,"收件",() -> chosen.add("one")),second=ribbon.item("two",KeyboardIcon.COMPUTER,"电脑",() -> chosen.add("two"));
            View page=ribbon.page(new View(context)); KeyButton gear=ribbon.settings("设置",() -> chosen.add("settings"));
            ribbon.render(KeyboardTheme.ALL[0],"two"); layout(parent,width,height);
            check(first.getWidth()==Math.round(44*density) && second.getWidth()==first.getWidth() && gear.getWidth()==first.getWidth(),"the column is 44 dp wide");
            check(left(page,ribbon)>=first.getWidth() && page.getWidth()>=width-Math.round((44+4)*density)-1 && page.getHeight()==height,"the content has the rest, at full height");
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
    /** The page 笔记 of 胶囊: the list, the one line of an empty page, what a tap is said to do, and what is reported. */
    private void notes(Context context) {
        float density=context.getResources().getDisplayMetrics().density; List<String> said=new ArrayList<>();
        CapsuleNotesPanel panel=new CapsuleNotesPanel(context,new CapsuleNotesPanel.Listener() {
            public void select(String id) { said.add("select "+id); } public void other(String id) { said.add("other "+id); } public void edit(String id) { said.add("edit "+id); }
            public void remove(String id) { said.add("remove "+id); } public void keepBuffer() { said.add("keep"); } public void close() { said.add("close"); }
        });
        String add=context.getString(R.string.clipboard_insert),commit=context.getString(R.string.item_commit);
        for(boolean low:new boolean[]{false,true}) for(KeyboardTheme theme:new KeyboardTheme[]{KeyboardTheme.ALL[0],KeyboardTheme.ALL[KeyboardTheme.ALL.length-1]}) {
            int width=Math.round((low?590:310)*density),height=Math.round((low?143:206)*density); FrameLayout parent=fixture(context,panel,width,height);
            View keep=panel.findViewWithTag("keyboard.notes.keep"),close=panel.findViewWithTag("keyboard.notes.close"),empty=panel.findViewWithTag("keyboard.notes.empty");
            panel.render(java.util.Collections.emptyList(),theme,false,false); layout(parent,width,height);
            check(empty.getVisibility()==View.VISIBLE && empty.getHeight()>0 && ((android.widget.TextView)empty).getLineCount()==1 && panel.findViewWithTag("keyboard.notes.entry")==null,"an empty page says so in one line");
            check(!keep.isEnabled() && close.isEnabled() && context.getString(R.string.capsule_keep_buffer).contentEquals(keep.getContentDescription()) && keep.getWidth()>close.getWidth(),"the action that keeps the Buffer's text is there and waits for a text");
            Bitmap nothing=picture(parent,width,height);
            List<CapsuleNotes.Note> two=java.util.Arrays.asList(new CapsuleNotes.Note("a","地址","上海市某路 1 号\n二单元",1,2),new CapsuleNotes.Note("b","","第一行\n第二行\n第三行",1,1));
            panel.render(two,theme,false,true); layout(parent,width,height);
            List<View> rows=new ArrayList<>(); collect(panel,"keyboard.notes.entry",rows);
            check(rows.size()==2 && empty.getVisibility()==View.GONE && keep.isEnabled(),"the notes are listed, the line of the empty page is gone, and a text in the Buffer can be kept");
            KeyButton first=(KeyButton)rows.get(0),second=(KeyButton)rows.get(1);
            check(first.getText().toString().equals("地址\n上海市某路 1 号 二单元") && second.getText().toString().equals("第一行\n第二行 第三行"),"a row is the title or the first line, and one line of the rest");
            check(first.getWidth()==panel.getWidth() && first.getHeight()>=Math.round(44*density) && top(second,panel)>=top(first,panel)+first.getHeight(),"a row has the width of the page and room for a finger");
            check(String.valueOf(first.getContentDescription()).startsWith(commit) && first.isLongClickable(),"without the Buffer a tap is said to put the note into the app");
            Bitmap listed=picture(parent,width,height); int changed=0; for(int y=0;y<height;y+=3) for(int x=0;x<width;x+=3) if(nothing.getPixel(x,y)!=listed.getPixel(x,y)) changed++;
            check(changed>0,"the list is drawn"); nothing.recycle(); listed.recycle();
            panel.render(two,theme,true,true); rows.clear(); collect(panel,"keyboard.notes.entry",rows);
            check(rows.size()==2 && String.valueOf(rows.get(0).getContentDescription()).startsWith(add),"with the Buffer a tap is said to add it");
            said.clear(); rows.get(1).performClick(); keep.performClick(); close.performClick(); check(said.equals(java.util.Arrays.asList("select b","keep","close")),"a tap, the keeping and the closing are reported, once each");
            View stale=rows.get(0); panel.render(java.util.Collections.singletonList(two.get(1)),theme,true,false); said.clear(); stale.performClick(); check(said.isEmpty() && !keep.isEnabled(),"a row that is no longer shown does nothing");
            panel.redact(); check(panel.findViewWithTag("keyboard.notes.entry")==null,"nothing of the notes stays in the views of a closed panel");
            parent.removeAllViews();
        }
    }
    private static void collect(View view,String tag,List<View> found) {
        if(tag.equals(view.getTag())) found.add(view);
        if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) collect(((ViewGroup)view).getChildAt(i),tag,found);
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
