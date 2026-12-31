package org.scholay.rimes.android;

import android.content.Context;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import java.util.ArrayList;
import java.util.List;

/**
 * A narrow column of icons on the left chooses what, and the content is on the right: a panel over the keys,
 * or, for the Buffer's tools, the keys themselves.
 * A host's own settings, where it has any, is the gear pinned at the bottom of the column.
 */
final class KeyboardRibbon extends LinearLayout {
    /** The column is narrower on a narrow keyboard. */
    static int columnDp(int keyboardWidthDp) { return keyboardWidthDp<=375?40:44; }
    private final LinearLayout items;
    private final FrameLayout content;
    private final List<KeyButton> buttons=new ArrayList<>();
    private final List<String> ids=new ArrayList<>();
    private final boolean compact;
    private KeyButton settings;
    private final LinearLayout column;

    private boolean opaque=true;
    /** @param compact a lower column for the landscape keyboard
     *  @param columnDp the width of the column, from {@link #columnDp} */
    KeyboardRibbon(Context context,String tag,boolean compact,int columnDp) {
        super(context); setOrientation(HORIZONTAL); setTag(tag); setClickable(true); this.compact=compact;
        column=new LinearLayout(context); column.setOrientation(VERTICAL); addView(column,new LayoutParams(dp(columnDp),-1));
        scroll=new ScrollView(context); scroll.setVerticalScrollBarEnabled(false); scroll.setOverScrollMode(OVER_SCROLL_NEVER); column.addView(scroll,new LayoutParams(-1,0,1));
        items=new LinearLayout(context); items.setOrientation(VERTICAL); scroll.addView(items,new ScrollView.LayoutParams(-1,-2));
        content=new FrameLayout(context); LayoutParams frame=new LayoutParams(0,-1,1); frame.leftMargin=dp(4); addView(content,frame);
    }
    /** Adds an item below the ones that are there. Its description is what TalkBack reads. */
    KeyButton item(String id,KeyboardIcon icon,String description,Runnable select) { return item(id,icon,description,select,null); }
    /** @param hold what a long press does; null leaves the item without one */
    KeyButton item(String id,KeyboardIcon icon,String description,Runnable select,Runnable hold) {
        KeyButton button=button(icon,description,select); button.setTag(getTag()+".item."+id);
        if(hold!=null) button.setOnLongClickListener(view -> { if(button.isEnabled()) hold.run(); return true; });
        LayoutParams cell=new LayoutParams(-1,dp(compact?30:38)); cell.bottomMargin=dp(4); items.addView(button,cell); buttons.add(button); ids.add(id); return button;
    }
    /** Takes every item away, for a column whose items are the user's own. */
    void clearItems() { items.removeAllViews(); buttons.clear(); ids.clear(); }
    /** The host's own settings, pinned at the bottom. */
    KeyButton settings(String description,Runnable open) {
        if(settings!=null) throw new IllegalStateException("One settings entry for a host");
        settings=button(KeyboardIcon.SETTINGS,description,open); settings.setTag(getTag()+".settings");
        column.addView(settings,new LayoutParams(-1,dp(compact?30:38))); return settings;
    }
    /** A page of this panel. All pages lie in the same place; the service shows the one that is selected. */
    <T extends View> T page(T view) { content.addView(view,new FrameLayout.LayoutParams(-1,-1)); return view; }
    /** A column that stands beside the keys, not over them, lets the keyboard's own background through. */
    void opaque(boolean value) { opaque=value; if(!value) { setBackgroundColor(0); setClickable(false); } }
    KeyButton button(int index) { return buttons.get(index); }
    private final ScrollView scroll;
    private String shownSelected;
    void render(KeyboardTheme theme,String selected) {
        if(opaque) setBackgroundColor(theme.palette(getContext()).background);
        for(int i=0;i<buttons.size();i++) {
            KeyButton button=buttons.get(i); button.theme(theme); boolean on=ids.get(i).equals(selected); if(button.isSelected()!=on) button.setSelected(on);
            // The selected item of a long column is brought into sight when the selection changes, and not while the user scrolls.
            if(on && !selected.equals(shownSelected)) scroll.post(() -> { if(button.getTop()<scroll.getScrollY()) scroll.scrollTo(0,button.getTop()); else if(button.getBottom()>scroll.getScrollY()+scroll.getHeight()) scroll.scrollTo(0,button.getBottom()-scroll.getHeight()); });
        }
        shownSelected=selected;
        if(settings!=null) settings.theme(theme);
    }
    List<String> ids() { return ids; }
    private KeyButton button(KeyboardIcon icon,String description,Runnable action) {
        KeyButton button=new KeyButton(getContext()); button.setText(description); button.setContentDescription(description); button.setTooltipText(description);
        button.icon(icon,20); button.appearance(true,true,true); button.shortcut(true);
        button.setOnClickListener(view -> { if(button.isEnabled()) action.run(); }); return button;
    }
    private int dp(float value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
