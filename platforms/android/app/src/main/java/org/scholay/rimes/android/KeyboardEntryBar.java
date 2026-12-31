package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.widget.LinearLayout;

/**
 * The idle candidate slot. At the left the switch of the Buffer, a layer that is on or off whatever else is shown:
 * a capsule, outlined while off, filled while on and then showing the tool in use. After a thin divider, as one track,
 * the three places that fill the lower area: 键盘, 胶囊 and 信箱, of which exactly one is selected.
 * Each has its picture and its name. What a tap or a hold does belongs to the service.
 */
final class KeyboardEntryBar extends LinearLayout {
    enum Entry {
        KEYBOARD("keyboard",R.string.entry_keyboard,KeyboardIcon.KEYBOARD),BUFFER("buffer",R.string.entry_buffer,KeyboardIcon.STACK_LAYERS),
        CAPSULE("capsule",R.string.entry_capsule,KeyboardIcon.CAPSULE),MAILBOX("mailbox",R.string.entry_mailbox,KeyboardIcon.INBOX);
        static final Entry[] ALL=values();
        /** The places of the selector, in their order. */
        static final Entry[] PLACES={KEYBOARD,CAPSULE,MAILBOX};
        final String id; final int title; final KeyboardIcon icon;
        Entry(String id,int title,KeyboardIcon icon) { this.id=id; this.title=title; this.icon=icon; }
    }
    interface Listener {
        void onEntryTap(Entry entry);
        void onEntryHold(Entry entry);
    }

    private final KeyButton[] buttons=new KeyButton[Entry.ALL.length];
    private final String[] titles=new String[buttons.length];
    private final LinearLayout track;
    private final android.view.View divider;
    private KeyboardIcon shownTool;
    private final GradientDrawable trackFill=new GradientDrawable();
    private final String on,off;
    private int shownUnread=-1,shownTrack=1; private Boolean shownBuffer;

    KeyboardEntryBar(Context context,Listener listener) {
        super(context);
        if(listener==null) throw new IllegalArgumentException("Entry listener is required");
        setOrientation(HORIZONTAL); setTag("keyboard.entries"); on=context.getString(R.string.entry_buffer_on); off=context.getString(R.string.entry_buffer_off);
        KeyButton buffer=button(context,listener,Entry.BUFFER); buffer.pill(true); addView(buffer,new LayoutParams(0,-1,1));
        divider=new android.view.View(context); divider.setTag("keyboard.entries.divider"); LayoutParams line=new LayoutParams(Math.max(1,dp(1)),dp(18)); line.gravity=android.view.Gravity.CENTER_VERTICAL; line.leftMargin=line.rightMargin=dp(5); addView(divider,line);
        // One track for the three places: they read as one selector, and the switch beside it as something else.
        track=new LinearLayout(context); track.setTag("keyboard.entries.places"); trackFill.setCornerRadius(dp(5)); track.setBackground(trackFill);
        addView(track,new LayoutParams(0,-1,3));
        for(Entry entry:Entry.PLACES) { KeyButton button=button(context,listener,entry); button.plain(true); track.addView(button,new LayoutParams(0,-1,1)); }
        buttons[Entry.KEYBOARD.ordinal()].setTooltipText(context.getString(R.string.entry_keyboard_settings)); buffer.setTooltipText(context.getString(R.string.entry_buffer_tools));
    }
    private KeyButton button(Context context,Listener listener,Entry entry) {
        KeyButton button=new KeyButton(context); int index=entry.ordinal();
        titles[index]=context.getString(entry.title); button.setText(titles[index]); button.setContentDescription(titles[index]);
        button.fontStyle(false,14,true); button.icon(entry.icon,14,true); button.appearance(true,true,true); button.setTag("keyboard.entry."+entry.id);
        button.setOnClickListener(view -> { if(button.isEnabled()) listener.onEntryTap(entry); });
        button.setOnLongClickListener(view -> { if(button.isEnabled()) listener.onEntryHold(entry); return true; });
        buttons[index]=button; return button;
    }

    /**
     * @param place which of 键盘, 胶囊 and 信箱 fills the lower area
     * @param bufferOn whether the Buffer is on
     * @param tool the picture of the Buffer's tool in use, shown in the switch while the Buffer is on; null for the plain Buffer
     * @param buffer whether the Buffer can be switched in this field now
     * @param hosts whether 胶囊 and 信箱 can open over this field now
     * @param unread texts in 信箱 that were not seen
     */
    void render(KeyboardTheme theme,Entry place,boolean bufferOn,KeyboardIcon tool,boolean buffer,boolean hosts,int unread) {
        if(place==Entry.BUFFER) throw new IllegalArgumentException("The Buffer is a layer, not a place");
        KeyboardTheme.Palette palette=theme.palette(getContext()); int fill=(palette.ink&0xffffff)|(palette.dark?0x1a000000:0x10000000);
        if(fill!=shownTrack) { shownTrack=fill; trackFill.setColor(fill); divider.setBackgroundColor((palette.ink&0xffffff)|0x40000000); }
        KeyboardIcon picture=bufferOn && tool!=null?tool:Entry.BUFFER.icon; if(picture!=shownTool) { shownTool=picture; buttons[Entry.BUFFER.ordinal()].icon(picture,14,true); }
        for(Entry entry:Entry.ALL) {
            KeyButton button=buttons[entry.ordinal()]; boolean selected=entry==Entry.BUFFER?bufferOn:entry==place;
            boolean enabled=entry==Entry.KEYBOARD || (entry==Entry.BUFFER?buffer:hosts);
            button.theme(theme); if(button.isSelected()!=selected) button.setSelected(selected);
            if(button.isEnabled()!=enabled) { if(!enabled) { button.cancelLongPress(); button.setPressed(false); } button.setEnabled(enabled); }
        }
        // The small gear says that the selected 键盘 opens its settings.
        buttons[Entry.KEYBOARD.ordinal()].hint(place==Entry.KEYBOARD?KeyboardIcon.SETTINGS:null);
        if(shownBuffer==null || shownBuffer!=bufferOn) { shownBuffer=bufferOn; buttons[Entry.BUFFER.ordinal()].setContentDescription(titles[Entry.BUFFER.ordinal()]+"，"+(bufferOn?on:off)); }
        if(unread!=shownUnread) {
            shownUnread=unread; KeyButton mailbox=buttons[Entry.MAILBOX.ordinal()]; String title=titles[Entry.MAILBOX.ordinal()];
            mailbox.dot(unread>0); mailbox.setContentDescription(unread>0?getResources().getString(R.string.entry_mailbox_unread,title,unread):title);
        }
    }
    KeyButton button(Entry entry) { return buttons[entry.ordinal()]; }

    private int dp(float value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
