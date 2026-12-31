package org.scholay.rimes.android;

import android.content.Context;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

/**
 * The pages of the keyboard's settings, shown to the right of the ribbon that chooses among them:
 * pets and skins first, then key layout and schemas, then the explicit actions.
 */
final class KeyboardAppearancePanel extends ScrollView {
    private final List<KeyButton> themes=new ArrayList<>(),actions=new ArrayList<>(),schemas=new ArrayList<>();
    private final KeyButton qwerty,nine,chord,split;
    private final LinearLayout pets,keys,more,schemaRow;
    private String schema="rimes_pinyin";
    static final String PETS="pets",KEYS="keys",MORE="more";
    private String page=PETS;
    private final TextView note;
    KeyboardAppearancePanel(Context context,Consumer<String> layout,Consumer<String> theme) {
        super(context); setFillViewport(true);
        LinearLayout column=column(); addView(column);
        pets=column(); column.addView(pets);
        note=new TextView(context); note.setTextSize(13); note.setPadding(dp(8),dp(4),dp(8),dp(4)); pets.addView(note);
        LinearLayout current=null;
        for(int i=0;i<KeyboardTheme.ALL.length;i++) {
            if(i%3==0) current=row(pets,48);
            KeyboardTheme option=KeyboardTheme.ALL[i];
            KeyButton item=button(current,option.glyph+" "+option.title,() -> theme.accept(option.id));
            item.setContentDescription("配色 "+option.title); themes.add(item);
        }
        keys=column(); column.addView(keys);
        LinearLayout layouts=row(keys,48);
        qwerty=button(layouts,"26 键 · QWERTY",() -> layout.accept("qwerty")); qwerty.setContentDescription("布局 26 键");
        nine=button(layouts,"9 键 · 拼音",() -> layout.accept("nineKey")); nine.setContentDescription("布局 9 键");
        schemaRow=row(keys,40);
        LinearLayout chords=row(keys,48);
        chord=button(chords,"并击 · 正交",() -> layout.accept("orthogonal")); chord.setContentDescription("布局 正交并击");
        split=button(chords,"并击 · 分体正交",() -> layout.accept("splitOrthogonal")); split.setContentDescription("布局 分体并击");
        more=column(); column.addView(more);
        show(PETS);
    }
    /** Each open starts with the pet chooser, rather than an unrelated settings page. */
    void showPets() { show(PETS); }
    String page() { return page; }
    void importedLayouts(org.scholay.rimes.core.ImportedKeyboardLayouts layouts,boolean imported) {
        qwerty.setEnabled(!imported || layouts==null || layouts.qwerty!=null);
        nine.setEnabled(!imported || layouts!=null && layouts.nineKey!=null);
        chord.setEnabled(true); split.setEnabled(true);
    }
    void show(String next) {
        if(!PETS.equals(next) && !KEYS.equals(next) && !MORE.equals(next)) throw new IllegalArgumentException("Unknown settings page");
        page=next;
        pets.setVisibility(PETS.equals(page)?View.VISIBLE:View.GONE); keys.setVisibility(KEYS.equals(page)?View.VISIBLE:View.GONE);
        more.setVisibility(MORE.equals(page)?View.VISIBLE:View.GONE); scrollTo(0,0);
    }
    void render(String layout,KeyboardTheme theme) {
        qwerty.setSelected(layout.equals("qwerty")); nine.setSelected(layout.equals("nineKey"));
        chord.setSelected(layout.equals("orthogonal")); split.setSelected(layout.equals("splitOrthogonal"));
        for(KeyButton button:new KeyButton[]{qwerty,nine,chord,split}) button.theme(theme);
        for(int i=0;i<schemas.size();i++) { schemas.get(i).theme(theme); schemas.get(i).setSelected(schema.equals(new String[]{"rimes_pinyin","rimes_ziranma","rimes_wubi","lingxi_wubi","isaac2026"}[i])); }
        for(KeyButton key:actions) key.theme(theme);
        note.setTextColor(theme.palette(getContext()).ink);
        note.setText("当前："+theme.title);
        for(int i=0;i<themes.size();i++) { KeyButton button=themes.get(i); button.theme(KeyboardTheme.ALL[i]); button.setSelected(KeyboardTheme.ALL[i]==theme); }
        setBackgroundColor(theme.palette(getContext()).background);
    }
    void schemes(String selected,Consumer<String> choose) {
        schema=selected;
        if(!schemas.isEmpty()) return;
        String[] ids={"rimes_pinyin","rimes_ziranma","rimes_wubi","lingxi_wubi","isaac2026"},names={"拼音","自然码","五笔","犀术五笔","isaac2026"};
        for(int i=0;i<ids.length;i++) { final String id=ids[i]; KeyButton key=button(schemaRow,names[i],() -> choose.accept(id)); key.setContentDescription("中文方案 "+names[i]); schemas.add(key); }
    }
    void action(String title,String description,Runnable perform) {
        KeyButton button=button(row(more,48),title,perform); button.setContentDescription(description);
        button.icon(description.equals("表情")?KeyboardIcon.SMILE:description.equals(getResources().getString(R.string.switch_keyboard))?KeyboardIcon.GLOBE
                :description.equals(getResources().getString(R.string.insert_all))?KeyboardIcon.SEND_ALL
                :description.equals(getResources().getString(R.string.clipboard_paste))?KeyboardIcon.WRITE
                :description.equals(getResources().getString(R.string.capsule_keep))?KeyboardIcon.SAVE
                :description.equals(getResources().getString(R.string.clipboard_history))?KeyboardIcon.STACK_LAYERS:KeyboardIcon.CLEAR,18,true);
        actions.add(button);
    }
    private LinearLayout column() { LinearLayout column=new LinearLayout(getContext()); column.setOrientation(LinearLayout.VERTICAL); return column; }
    private LinearLayout row(LinearLayout column,int height) {
        LinearLayout row=new LinearLayout(getContext()); column.addView(row,new LinearLayout.LayoutParams(-1,dp(height))); return row;
    }
    private KeyButton button(LinearLayout row,String text,Runnable action) {
        KeyButton button=new KeyButton(getContext()); button.setText(text); button.font(14); button.appearance(false,false,true);
        button.setOnClickListener(v -> action.run()); row.addView(button,new LinearLayout.LayoutParams(0,-1,1)); return button;
    }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
