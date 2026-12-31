package org.scholay.rimes.core;

import org.junit.Test;
import static org.junit.Assert.*;
import static org.scholay.rimes.core.CustomKeyboardLayout.Action.*;

public final class LayoutEditorTest {
    private static LayoutEditor editor() { return new LayoutEditor(CustomKeyboardLayout.templates().get(0)); }
    @Test public void aMovedLetterExistsOnce() {
        LayoutEditor editor=editor(); editor.selected="qwerty.q"; assertTrue(editor.assign(CHARACTER,"m"));
        assertEquals("m",editor.key("qwerty.q").text); assertTrue(editor.key("qwerty.m").empty()); assertFalse(editor.placed(CHARACTER,"q")); assertTrue(editor.problem().contains("空白槽位"));
        editor.selected=null; assertTrue("The first empty slot is used",editor.assign(CHARACTER,"q")); assertEquals("qwerty.m",editor.selected); assertNull(editor.problem());
        editor.undo(); editor.undo(); assertEquals("q",editor.key("qwerty.q").text); editor.redo(); assertEquals("m",editor.key("qwerty.q").text);
        editor.reset(); assertNull(editor.problem()); editor.selected=null; assertFalse(editor.assign(EMOJI,""));
    }
    @Test public void keysSwapWithNeighboursAndKeepTheirSlotsWidth() {
        LayoutEditor editor=editor(); editor.selected="qwerty.space"; editor.move(0,1); assertEquals(BACKSPACE,editor.key("qwerty.space").action); assertEquals(2.8,editor.key("qwerty.space").width,0);
        editor.selected="qwerty.p"; editor.move(1,0); assertEquals("p",editor.key("qwerty.l").text); editor.move(3,0); assertEquals("p",editor.key("qwerty.l").text); assertNull(editor.problem());
    }
    @Test public void rowsCanBeCutAnew() {
        LayoutEditor editor=editor(); assertEquals("10,9,7,7",editor.pattern()); editor.repartition("7，7 6/6,7"); assertEquals(5,editor.draft.rows.size()); assertNull(editor.problem());
        editor.repartition("5"); assertTrue(editor.problem().contains("缺少字母键")); editor.undo(); assertNull(editor.problem());
        for(String wrong:new String[]{"","17","0,3","a","9,9,9,9,9,9,9"}) try { editor.repartition(wrong); fail(wrong); } catch(IllegalArgumentException expected) { assertEquals(5,editor.draft.rows.size()); }
    }
    @Test public void theOriginalIsNeverTouched() { CustomKeyboardLayout layout=CustomKeyboardLayout.templates().get(0); LayoutEditor editor=new LayoutEditor(layout); editor.draft.rows.get(0).get(0).text="?"; assertEquals("q",layout.rows.get(0).get(0).text); }
}
