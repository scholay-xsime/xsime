package org.scholay.rimes.android;

import android.content.Context;
import android.widget.LinearLayout;

/**
 * The four places of the keyboard, in the idle candidate slot: the top row chooses where.
 * Each has its picture and its name, selected or not.
 * Exactly one is selected. What a tap or a hold does belongs to the service.
 */
final class KeyboardEntryBar extends LinearLayout {
    enum Entry {
        KEYBOARD("keyboard",R.string.entry_keyboard,KeyboardIcon.KEYBOARD),BUFFER("buffer",R.string.entry_buffer,KeyboardIcon.STACK_LAYERS),
        CAPSULE("capsule",R.string.entry_capsule,KeyboardIcon.CAPSULE),MAILBOX("mailbox",R.string.entry_mailbox,KeyboardIcon.INBOX);
        static final Entry[] ALL=values();
        final String id; final int title; final KeyboardIcon icon;
        Entry(String id,int title,KeyboardIcon icon) { this.id=id; this.title=title; this.icon=icon; }
    }
    interface Listener {
        void onEntryTap(Entry entry);
        void onEntryHold(Entry entry);
    }

    private final KeyButton[] buttons=new KeyButton[Entry.ALL.length];
    private final String[] titles=new String[buttons.length];
    private int shownUnread=-1;

    KeyboardEntryBar(Context context,Listener listener) {
        super(context);
        if(listener==null) throw new IllegalArgumentException("Entry listener is required");
        setOrientation(HORIZONTAL); setTag("keyboard.entries");
        for(Entry entry:Entry.ALL) {
            KeyButton button=new KeyButton(context); int index=entry.ordinal();
            titles[index]=context.getString(entry.title); button.setText(titles[index]); button.setContentDescription(titles[index]);
            button.fontStyle(false,14,true); button.icon(entry.icon,14,true); button.appearance(true,true,true); button.shortcut(true); button.setTag("keyboard.entry."+entry.id);
            button.setOnClickListener(view -> { if(button.isEnabled()) listener.onEntryTap(entry); });
            button.setOnLongClickListener(view -> { if(button.isEnabled()) listener.onEntryHold(entry); return true; });
            LayoutParams cell=new LayoutParams(0,-1,1); if(index>0) cell.leftMargin=dp(6);
            addView(button,cell); buttons[index]=button;
        }
        String settings=context.getString(R.string.entry_keyboard_settings);
        buttons[Entry.KEYBOARD.ordinal()].setTooltipText(settings); buttons[Entry.BUFFER.ordinal()].setTooltipText(context.getString(R.string.entry_buffer_tools));
    }

    /**
     * @param buffer whether this field may have a Buffer now
     * @param hosts whether 胶囊 and 信箱 can open over this field now
     * @param unread texts in 信箱 that were not seen
     */
    void render(KeyboardTheme theme,Entry selected,boolean buffer,boolean hosts,int unread) {
        for(Entry entry:Entry.ALL) {
            KeyButton button=buttons[entry.ordinal()]; boolean on=entry==selected;
            boolean enabled=entry==Entry.KEYBOARD || (entry==Entry.BUFFER?buffer:hosts);
            button.theme(theme); if(button.isSelected()!=on) button.setSelected(on);
            if(button.isEnabled()!=enabled) { if(!enabled) { button.cancelLongPress(); button.setPressed(false); } button.setEnabled(enabled); }
        }
        // The small gear says that the selected 键盘 opens its settings.
        buttons[Entry.KEYBOARD.ordinal()].hint(selected==Entry.KEYBOARD?KeyboardIcon.SETTINGS:null);
        if(unread!=shownUnread) {
            shownUnread=unread; KeyButton mailbox=buttons[Entry.MAILBOX.ordinal()]; String title=titles[Entry.MAILBOX.ordinal()];
            mailbox.dot(unread>0); mailbox.setContentDescription(unread>0?getResources().getString(R.string.entry_mailbox_unread,title,unread):title);
        }
    }
    KeyButton button(Entry entry) { return buttons[entry.ordinal()]; }

    private int dp(float value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
