package org.scholay.rimes.android;

import android.content.Context;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.Collections;
import java.util.List;

/** 胶囊 › 笔记 in the keyboard: the kept texts. A tap uses one, a hold offers the rest; the Buffer's text can be kept from here. */
final class CapsuleNotesPanel extends LinearLayout {
    interface Listener {
        /** A tap: into the Buffer while it is on, into the app while it is off. */
        void select(String id);
        void other(String id);
        void edit(String id);
        void remove(String id);
        void keepBuffer();
        void close();
    }
    private final Listener listener;
    private final TextView heading,empty;
    private final KeyButton keep,close;
    private final LinearLayout entries;
    private final KeyboardItemMenu menu=new KeyboardItemMenu();
    private List<CapsuleNotes.Note> shown=Collections.emptyList();
    private KeyboardTheme shownTheme; private boolean toBuffer=true; private long presentation;

    CapsuleNotesPanel(Context context,Listener listener) {
        super(context); setOrientation(VERTICAL); this.listener=listener; setTag("keyboard.notes");
        heading=new TextView(context); heading.setText(R.string.capsule_notes); heading.setTextSize(16); heading.setPadding(dp(8),dp(6),dp(8),dp(2)); addView(heading);
        LinearLayout actions=new LinearLayout(context); addView(actions,new LayoutParams(-1,dp(40)));
        keep=button(actions,getResources().getString(R.string.capsule_keep_buffer),listener::keepBuffer,3); keep.setTag("keyboard.notes.keep");
        close=button(actions,getResources().getString(R.string.clipboard_close),listener::close,1); close.setTag("keyboard.notes.close");
        empty=new TextView(context); empty.setText(R.string.capsule_notes_empty); empty.setTextSize(14); empty.setPadding(dp(8),dp(10),dp(8),dp(6)); empty.setTag("keyboard.notes.empty"); addView(empty);
        ScrollView scroll=new ScrollView(context); scroll.setFillViewport(true); addView(scroll,new LayoutParams(-1,0,1));
        entries=new LinearLayout(context); entries.setOrientation(VERTICAL); scroll.addView(entries);
    }
    /**
     * @param buffer whether a tap adds the note to the Buffer; without a Buffer it goes into the app
     * @param canKeep whether the Buffer holds a text that can be kept now
     */
    void render(List<CapsuleNotes.Note> notes,KeyboardTheme theme,boolean buffer,boolean canKeep) {
        KeyboardTheme.Palette palette=theme.palette(getContext()); setBackgroundColor(palette.background); heading.setTextColor(palette.ink); empty.setTextColor(palette.ink);
        keep.theme(theme); close.theme(theme); if(keep.isEnabled()!=canKeep) keep.setEnabled(canKeep); empty.setVisibility(notes.isEmpty()?VISIBLE:GONE);
        boolean unchanged=theme==shownTheme && buffer==toBuffer && notes.size()==shown.size();
        for(int i=0;unchanged && i<notes.size();i++) unchanged=notes.get(i).id.equals(shown.get(i).id) && notes.get(i).updated==shown.get(i).updated && notes.get(i).text.equals(shown.get(i).text) && notes.get(i).title.equals(shown.get(i).title);
        if(unchanged) return;
        shown=notes; shownTheme=theme; toBuffer=buffer; entries.removeAllViews(); menu.dismiss(); final long token=++presentation;
        String add=getResources().getString(R.string.clipboard_insert),commit=getResources().getString(R.string.item_commit),edit=getResources().getString(R.string.capsule_edit),delete=getResources().getString(R.string.item_delete);
        for(CapsuleNotes.Note note:notes) {
            String first=note.heading(),rest=note.preview(),label=rest.isEmpty()?first:first+"\n"+rest;
            KeyButton item=button(entries,label,() -> { if(token==presentation) listener.select(note.id); },0); item.setLayoutParams(new LayoutParams(-1,dp(52)));
            item.setMaxLines(2); item.setSingleLine(false); item.theme(theme); item.setTag("keyboard.notes.entry"); item.setContentDescription((buffer?add:commit)+": "+first+(rest.isEmpty()?"":", "+rest));
            item.setOnLongClickListener(view -> {
                if(token==presentation) menu.show(item,theme,new String[]{buffer?commit:add,edit,delete},new String[]{"other","edit","delete"},new Runnable[]{
                        () -> { if(token==presentation) listener.other(note.id); },() -> { if(token==presentation) listener.edit(note.id); },() -> { if(token==presentation) listener.remove(note.id); }});
                return true;
            });
        }
    }
    /** Nothing of the notes stays behind in views once the panel is closed. */
    void redact() { menu.dismiss(); presentation++; entries.removeAllViews(); shown=Collections.emptyList(); shownTheme=null; }
    private KeyButton button(LinearLayout row,String text,Runnable action,float weight) {
        KeyButton button=new KeyButton(getContext()); button.setText(text); button.font(13); button.setContentDescription(text);
        button.setOnClickListener(v -> action.run()); row.addView(button,new LayoutParams(0,-1,weight)); return button;
    }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
