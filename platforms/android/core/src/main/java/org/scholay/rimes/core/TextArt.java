package org.scholay.rimes.core;

import java.text.BreakIterator;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/** Text pictures on a fixed grid; the prompt and the grid rule of the shared TextArt.swift. */
public final class TextArt {
    public static final int[] SIZES={8,10,12,14};
    private static final List<String> PALETTE=Arrays.asList("⬛","⬜","🟥","🟧","🟨","🟩","🟦","🟪","🟫");
    public final boolean blocks; public final int size;
    public TextArt(boolean blocks,int size) { this.blocks=blocks; this.size=Math.min(20,Math.max(4,size)); }
    private String background() { return blocks?"⬜":"\u3000"; }
    public String instruction() {
        String cells=blocks?"只能使用这 9 个方块字符，每个字符是一格：⬛黑 ⬜白 🟥红 🟧橙 🟨黄 🟩绿 🟦蓝 🟪紫 🟫棕。背景用 ⬜。"
            :"可以使用任何字符：汉字、全角符号与标点、字母、emoji 都行，每个字符算一格。为了在聊天软件里对齐，优先用全角字符（汉字、全角符号、emoji），用笔画疏密不同的字表现明暗与轮廓，背景用全角空格（　，U+3000）。";
        return "你是像素画师。把用户描述的东西画成 "+size+" 格宽、"+size+" 行高的文字画。\n要求：\n1. "+cells+"\n2. 必须正好 "+size+" 行，每行正好 "+size+" 格，行与行上下对齐，构成一个稳定的矩形画框。\n3. 主体居中、轮廓清楚，一眼能认出画的是什么。\n4. 只输出画本身：不要标题、解释、代码块标记、行号，也不要空行。";
    }
    /** Exactly size rows of size allowed cells, whatever the reply looked like. */
    public List<String> normalize(String reply) {
        List<List<String>> rows=new ArrayList<>();
        for(String line:reply.split("[\\n\\r\\u000b\\u000c\\u0085\\u2028\\u2029]+")) {
            String bare=line.trim(); if(bare.startsWith("```") || !blocks && (bare.endsWith(":") || bare.endsWith("："))) continue;
            List<String> cells=new ArrayList<>(); BreakIterator parts=BreakIterator.getCharacterInstance(Locale.ROOT); parts.setText(line);
            for(int from=parts.first(),to=parts.next();to!=BreakIterator.DONE;from=to,to=parts.next()) {
                String cell=line.substring(from,to); if(blocks) { if(PALETTE.contains(cell)) cells.add(cell); } else if(cell.equals(" ")) cells.add(background()); else if(!cell.codePoints().allMatch(c -> Character.getType(c)==Character.CONTROL || Character.getType(c)==Character.FORMAT)) cells.add(cell);
            }
            if(!cells.isEmpty() && rows.size()<size) rows.add(cells);
        }
        List<String> grid=new ArrayList<>(); int top=(size-rows.size())/2; String blank=String.join("",Collections.nCopies(size,background()));
        for(int i=0;i<size;i++) {
            if(i<top || i-top>=rows.size()) { grid.add(blank); continue; }
            List<String> row=rows.get(i-top); StringBuilder text=new StringBuilder(); for(int cell=0;cell<size;cell++) text.append(cell<row.size()?row.get(cell):background()); grid.add(text.toString());
        }
        return grid;
    }
}
