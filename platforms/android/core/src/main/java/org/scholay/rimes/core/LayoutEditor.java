package org.scholay.rimes.core;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** Every change a person can make to a layout draft, with undo. Moving a letter never makes a second one. */
public final class LayoutEditor {
    private static final int MAX_HISTORY=60;
    public final CustomKeyboardLayout original; public CustomKeyboardLayout draft; public String selected;
    private final ArrayDeque<CustomKeyboardLayout> past=new ArrayDeque<>(),future=new ArrayDeque<>();
    public LayoutEditor(CustomKeyboardLayout layout) { original=layout.copy(); draft=layout.copy(); }
    public void record() { past.push(draft.copy()); if(past.size()>MAX_HISTORY) past.removeLast(); future.clear(); }
    public boolean canUndo() { return !past.isEmpty(); }
    public boolean canRedo() { return !future.isEmpty(); }
    public void undo() { if(!past.isEmpty()) { future.push(draft); draft=past.pop(); forget(); } }
    public void redo() { if(!future.isEmpty()) { past.push(draft); draft=future.pop(); forget(); } }
    public void reset() { record(); draft=original.copy(); selected=null; }
    private void forget() { if(key(selected)==null) selected=null; }
    public CustomKeyboardLayout.Key key(String id) { for(CustomKeyboardLayout.Key key:draft.keys()) if(key.id.equals(id)) return key; return null; }
    /** Row and column, or null. */
    public int[] position(String id) {
        for(int r=0;r<draft.rows.size();r++) for(int c=0;c<draft.rows.get(r).size();c++) if(draft.rows.get(r).get(c).id.equals(id)) return new int[]{r,c}; return null;
    }
    public boolean placed(CustomKeyboardLayout.Action action,String text) { for(CustomKeyboardLayout.Key key:draft.keys()) if(key.action==action && (action!=CustomKeyboardLayout.Action.CHARACTER || key.text.equals(text))) return true; return false; }
    /** Puts a letter or function into the selected slot, or the first empty one; false when there is none. */
    public boolean assign(CustomKeyboardLayout.Action action,String text) {
        if(key(selected)==null) { selected=null; for(CustomKeyboardLayout.Key key:draft.keys()) if(key.empty()) { selected=key.id; break; } }
        CustomKeyboardLayout.Key target=key(selected); if(target==null) return false; if(target.action==action && target.text.equals(text)) return true;
        record(); boolean letter=action==CustomKeyboardLayout.Action.CHARACTER;
        if(!letter || !text.isEmpty()) for(CustomKeyboardLayout.Key key:draft.keys()) if(key.action==action && (!letter || key.text.equals(text))) { key.action=CustomKeyboardLayout.Action.CHARACTER; key.text=""; }
        target.action=action; target.text=text; return true;
    }
    public void swap(String first,String second) {
        if(first.equals(second) || key(first)==null || key(second)==null) return; record(); CustomKeyboardLayout.Key a=key(first),b=key(second);
        CustomKeyboardLayout.Action action=a.action; String text=a.text; a.action=b.action; a.text=b.text; b.action=action; b.text=text; selected=second;
    }
    public void move(int row,int column) {
        int[] at=position(selected); if(at==null) return; int r=at[0]+row; if(r<0 || r>=draft.rows.size()) return; List<CustomKeyboardLayout.Key> next=draft.rows.get(r);
        int c=row==0?at[1]+column:Math.min(at[1],next.size()-1); if(c>=0 && c<next.size()) swap(selected,next.get(c).id);
    }
    public String pattern() { StringBuilder out=new StringBuilder(); for(List<CustomKeyboardLayout.Key> row:draft.rows) out.append(out.length()==0?"":",").append(row.size()); return out.toString(); }
    /** "10,9,7,7": how many slots each row has. Keys keep their order. */
    public void repartition(String pattern) {
        List<Integer> counts=new ArrayList<>(); int total=0; boolean good=true;
        for(String part:pattern.split("[,，/／ ]+")) if(!part.isEmpty()) { int count=part.matches("[0-9]{1,2}")?Integer.parseInt(part):0; good&=count>=1 && count<=16; total+=count; counts.add(count); }
        if(!good || counts.isEmpty() || counts.size()>6 || total>80) throw new IllegalArgumentException("请输入 1–6 行，每行 1–16 个槽位，总数不超过 80，例如 10,9,7,7。");
        record(); List<CustomKeyboardLayout.Key> keys=draft.keys(); int cursor=0; draft.rows=new ArrayList<>();
        for(int count:counts) { List<CustomKeyboardLayout.Key> row=new ArrayList<>(); for(int i=0;i<count;i++,cursor++) row.add(cursor<keys.size()?keys.get(cursor):new CustomKeyboardLayout.Key()); draft.rows.add(row); }
        selected=null;
    }
    /** a–z, then every other character the layout has had. */
    public List<String> characters() {
        List<String> all=new ArrayList<>(); for(char c='a';c<='z';c++) all.add(String.valueOf(c));
        for(CustomKeyboardLayout layout:new CustomKeyboardLayout[]{original,draft}) for(CustomKeyboardLayout.Key key:layout.keys()) if(key.action==CustomKeyboardLayout.Action.CHARACTER && !key.text.isEmpty() && !all.contains(key.text)) all.add(key.text);
        return all;
    }
    public String problem() { try { draft.validated(); return null; } catch(IllegalArgumentException error) { return error.getMessage(); } }
    public Map<String,Object> save() { return draft.encode(); }
}
