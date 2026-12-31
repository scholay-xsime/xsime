package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.PopupWindow;

/** The small menu of a held item of a panel: the other thing to do with it, and deleting it. A touch anywhere else closes it. */
final class KeyboardItemMenu {
    private PopupWindow window;

    /** The first title is the other thing to do with the item; the last deletes it. */
    void show(View anchor,KeyboardTheme theme,String other,Runnable otherAction,String delete,Runnable deleteAction) {
        show(anchor,theme,new String[]{other,delete},new String[]{"other","delete"},new Runnable[]{otherAction,deleteAction});
    }
    /** @param ids the ends of the items' tags, after {@code keyboard.item.menu.} */
    void show(View anchor,KeyboardTheme theme,String[] titles,String[] ids,Runnable[] actions) {
        dismiss(); if(!anchor.isAttachedToWindow()) return;
        Context context=anchor.getContext(); float density=context.getResources().getDisplayMetrics().density; KeyboardTheme.Palette palette=theme.palette(context);
        LinearLayout box=new LinearLayout(context); box.setOrientation(LinearLayout.VERTICAL); box.setTag("keyboard.item.menu");
        int edge=Math.round(4*density); box.setPadding(edge,edge,edge,edge);
        GradientDrawable back=new GradientDrawable(); back.setColor(palette.background); back.setCornerRadius(10*density); back.setStroke(Math.max(1,Math.round(density*0.7f)),(palette.ink&0xffffff)|0x33000000); box.setBackground(back);
        // Low rows, so that four of them stand inside a landscape keyboard.
        for(int i=0;i<titles.length;i++) box.addView(item(context,theme,titles[i],"keyboard.item.menu."+ids[i],actions[i]),new LinearLayout.LayoutParams(-1,Math.round((titles.length>2?34:40)*density)));
        PopupWindow popup=new PopupWindow(box,Math.round(160*density),-2); popup.setBackgroundDrawable(new ColorDrawable(0)); popup.setOutsideTouchable(true); popup.setFocusable(false); popup.setElevation(6*density);
        // An input method's window may be on its way out; then there is no menu, and nothing else is lost.
        try { popup.showAsDropDown(anchor,Math.round(24*density),-anchor.getHeight()/2); window=popup; } catch(RuntimeException gone) { window=null; }
    }
    void dismiss() { if(window!=null) { PopupWindow old=window; window=null; try { old.dismiss(); } catch(RuntimeException gone) { /* its window left first */ } } }

    private KeyButton item(Context context,KeyboardTheme theme,String title,String tag,Runnable action) {
        KeyButton button=new KeyButton(context); button.setText(title); button.setContentDescription(title); button.font(15); button.plain(true); button.theme(theme); button.setTag(tag);
        button.setOnClickListener(view -> { dismiss(); action.run(); }); return button;
    }
}
