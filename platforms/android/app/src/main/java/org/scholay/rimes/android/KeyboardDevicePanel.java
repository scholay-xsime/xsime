package org.scholay.rimes.android;

import android.content.Context;
import android.text.TextUtils;
import android.text.format.DateUtils;
import android.util.LruCache;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.function.Consumer;

/** The two pages of 信箱: the texts that came, and the computers to send to. A tap on a text adds it to the Buffer, or, without a Buffer, puts it into the app. */
final class KeyboardDevicePanel extends LinearLayout {
    private final TextView heading,note;
    private final KeyButton close;
    private final ListView list;
    private final Consumer<DeviceInbox.Item> select,other,keep,remove;
    private final KeyboardItemMenu menu=new KeyboardItemMenu();
    private boolean toBuffer=true;
    private final Consumer<DeviceState.Device> send;
    /** The beginnings of what was on the screen, for as long as the list is open. */
    private final LruCache<String,DeviceInbox.Preview> previews=new LruCache<>(60);
    private List<?> rows=Collections.emptyList();
    private Set<String> fresh=Collections.emptySet();
    private DeviceInbox inbox; private String direct,shownNote=""; private KeyboardTheme theme=KeyboardTheme.ALL[0]; private int freshShown;
    private final BaseAdapter adapter=new BaseAdapter() {
        @Override public int getCount() { return rows.size(); }
        @Override public Object getItem(int position) { return rows.get(position); }
        @Override public long getItemId(int position) { return position; }
        @Override public int getViewTypeCount() { return 2; }
        @Override public int getItemViewType(int position) { return rows.get(position) instanceof DeviceState.Device?1:0; }
        @Override public View getView(int position,View old,ViewGroup parent) { Object item=rows.get(position); return item instanceof DeviceState.Device?computer((DeviceState.Device)item,(KeyButton)old):text((DeviceInbox.Item)item,old==null?new Row(getContext()):(Row)old); }
    };

    KeyboardDevicePanel(Context context,Consumer<DeviceInbox.Item> select,Consumer<DeviceInbox.Item> other,Consumer<DeviceInbox.Item> keep,Consumer<DeviceInbox.Item> remove,Consumer<DeviceState.Device> send,Runnable closeAction) {
        super(context); setOrientation(VERTICAL); this.select=select; this.other=other; this.keep=keep; this.remove=remove; this.send=send; setTag("keyboard.devices");
        LinearLayout top=new LinearLayout(context); top.setGravity(Gravity.CENTER_VERTICAL); addView(top,new LayoutParams(-1,dp(40)));
        heading=new TextView(context); heading.setTextSize(16); heading.setPadding(dp(8),0,dp(8),0); top.addView(heading,new LayoutParams(0,-2,1));
        close=new KeyButton(context); close.setText(R.string.clipboard_close); close.setContentDescription(context.getString(R.string.clipboard_close)); close.font(13); close.setTag("keyboard.devices.close"); close.setOnClickListener(view -> closeAction.run()); top.addView(close,new LayoutParams(dp(72),-1));
        note=new TextView(context); note.setTextSize(13); note.setPadding(dp(8),dp(4),dp(8),dp(6)); note.setTag("keyboard.devices.note"); note.setAccessibilityLiveRegion(ACCESSIBILITY_LIVE_REGION_POLITE); addView(note);
        list=new ListView(context); list.setDivider(null); list.setAdapter(adapter); list.setTag("keyboard.devices.list"); addView(list,new LayoutParams(-1,0,1));
    }
    /** @param buffer whether a tap adds the text to the Buffer; without a Buffer it goes into the app */
    void inbox(DeviceInbox source,Set<String> isNew,String line,KeyboardTheme theme,boolean buffer) {
        inbox=source; if(buffer!=toBuffer) { toBuffer=buffer; rows=Collections.emptyList(); } draw("收件",line,source.items(),isNew,null,theme);
    }
    /** @param line what stands in the way of sending, or nothing */
    void computers(List<DeviceState.Device> computers,DeviceState.Device used,String line,KeyboardTheme theme) { draw("电脑",line,computers,Collections.emptySet(),used==null?null:used.id,theme); }
    private void draw(String title,String line,List<?> next,Set<String> isNew,String used,KeyboardTheme colors) {
        heading.setText(title); if(!line.equals(shownNote)) { shownNote=line; note.setText(line); } note.setVisibility(line.isEmpty()?GONE:VISIBLE);
        if(next.equals(rows) && colors==theme && java.util.Objects.equals(used,direct) && isNew.size()==freshShown) return;
        menu.dismiss(); rows=next; fresh=isNew; freshShown=isNew.size(); direct=used; theme=colors; KeyboardTheme.Palette palette=colors.palette(getContext()); setBackgroundColor(palette.background); heading.setTextColor(palette.ink); note.setTextColor(palette.ink); close.theme(colors); adapter.notifyDataSetChanged();
    }
    /** Nothing of the texts stays behind in views once the list is closed. */
    void redact() { menu.dismiss(); rows=Collections.emptyList(); fresh=Collections.emptySet(); freshShown=0; shownNote=""; note.setText(""); previews.evictAll(); adapter.notifyDataSetChanged(); list.setAdapter(adapter); }

    private KeyButton computer(DeviceState.Device item,KeyButton old) {
        KeyButton key=old==null?new KeyButton(getContext()):old; key.setLayoutParams(new ListView.LayoutParams(-1,dp(46))); key.font(15); key.setText(item.name); key.icon(item.id.equals(direct)?KeyboardIcon.CHECK:KeyboardIcon.COMPUTER,18,true); key.theme(theme);
        key.setContentDescription("发送到“"+item.name+"”"+(item.id.equals(direct)?"，上次发到这台":"")); key.setTag("keyboard.devices.computer"); key.setOnClickListener(view -> { if(rows.contains(item)) send.accept(item); }); return key;
    }
    private final class Row extends LinearLayout {
        final TextView title,excerpt,from; final View dot; final KeyButton delete; final LinearLayout words;
        Row(Context context) {
            super(context); setLayoutParams(new ListView.LayoutParams(-1,-2)); setPadding(dp(8),dp(6),0,dp(6)); setMinimumHeight(dp(56)); setGravity(Gravity.CENTER_VERTICAL);
            dot=new View(context); LayoutParams place=new LayoutParams(dp(7),dp(7)); place.rightMargin=dp(7); addView(dot,place);
            words=new LinearLayout(context); words.setOrientation(VERTICAL); addView(words,new LayoutParams(0,-2,1)); title=line(13,1); title.setTypeface(null,android.graphics.Typeface.BOLD); excerpt=line(15,2); from=line(12,1);
            delete=new KeyButton(context); delete.icon(KeyboardIcon.CLEAR,16); delete.plain(true); delete.setText("×"); delete.setContentDescription("删除这条文字"); delete.setTag("keyboard.devices.delete"); addView(delete,new LayoutParams(dp(44),dp(44)));
        }
        private TextView line(int size,int lines) { TextView view=new TextView(getContext()); view.setTextSize(size); view.setMaxLines(lines); view.setEllipsize(TextUtils.TruncateAt.END); words.addView(view); return view; }
    }
    private View text(DeviceInbox.Item item,Row row) {
        DeviceInbox.Preview preview=previews.get(item.id); if(preview==null && (preview=inbox.preview(item))!=null) previews.put(item.id,preview);
        KeyboardTheme.Palette palette=theme.palette(getContext()); boolean isNew=fresh.contains(item.id); int quiet=palette.ink&0xffffff|0xb3000000;
        android.graphics.drawable.GradientDrawable round=new android.graphics.drawable.GradientDrawable(); round.setShape(android.graphics.drawable.GradientDrawable.OVAL); round.setColor(palette.accentText); row.dot.setBackground(round); row.dot.setVisibility(isNew?VISIBLE:INVISIBLE);
        row.title.setTextColor(palette.ink); row.excerpt.setTextColor(palette.ink); row.from.setTextColor(quiet); row.delete.theme(theme);
        String said=preview==null?"这条读不出来。":preview.excerpt.isEmpty()?"（空白文字）":preview.excerpt; long now=System.currentTimeMillis();
        String from=preview==null?"":preview.deviceName+" · "+(now-item.receivedAt<DateUtils.MINUTE_IN_MILLIS?"刚刚":DateUtils.getRelativeTimeSpanString(item.receivedAt,now,DateUtils.MINUTE_IN_MILLIS))+" · "+preview.characters+" 字";
        row.title.setText(preview==null?"":preview.title); row.title.setVisibility(preview==null || preview.title.isEmpty()?GONE:VISIBLE); row.excerpt.setText(said); row.from.setText(from); row.from.setVisibility(from.isEmpty()?GONE:VISIBLE);
        row.setTag("keyboard.devices.text"); String add=getResources().getString(R.string.clipboard_insert),commit=getResources().getString(R.string.item_commit); boolean buffer=toBuffer;
        row.setContentDescription((isNew?"新，":"")+(buffer?add:commit)+"："+(preview==null || preview.title.isEmpty()?"":preview.title+"，")+said+(from.isEmpty()?"":"，"+from));
        row.setOnClickListener(view -> { if(rows.contains(item)) select.accept(item); });
        row.setOnLongClickListener(view -> { if(rows.contains(item)) menu.show(row,theme,new String[]{buffer?commit:add,getResources().getString(R.string.capsule_keep),getResources().getString(R.string.item_delete)},new String[]{"other","keep","delete"},new Runnable[]{
                () -> { if(rows.contains(item)) other.accept(item); },() -> { if(rows.contains(item)) keep.accept(item); },() -> { if(rows.contains(item)) remove.accept(item); }}); return true; }); row.delete.setOnClickListener(view -> { if(rows.contains(item)) remove.accept(item); }); return row;
    }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
