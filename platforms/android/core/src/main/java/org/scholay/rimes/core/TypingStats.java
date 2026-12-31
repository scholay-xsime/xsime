package org.scholay.rimes.core;

import java.text.BreakIterator;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Typing speed in the default Buffer, counted on the phone only. The same rules as the iPhone's
 * BufferLiveTypingMetrics and TypingSessionTotals; it holds numbers and never any typed text.
 */
public final class TypingStats {
    /** Free typing has no start or finish, so a burst is delimited by silence. */
    public static final double BURST_IDLE_SECONDS=6;
    public static final String LINK="https://github.com/scholay-xsime/xsime";

    /** Point-in-time figures; a figure that cannot be stated truthfully is NaN. */
    public static final class Figures {
        public final int characters; public final double average,peak,codeLength,keysPerSecond;
        public Figures(int characters,double average,double peak,double codeLength,double keysPerSecond) {
            this.characters=Math.max(0,characters); this.average=valid(average); this.peak=valid(peak);
            this.codeLength=valid(codeLength); this.keysPerSecond=valid(keysPerSecond);
        }
        private static double valid(double value) { return Double.isNaN(value) || Double.isInfinite(value) || value<0?Double.NaN:value; }
    }
    /** The stretch being typed now. */
    private int burstKeys,burstCharacters; private double burstStart=Double.NaN,last=Double.NaN;
    /** The whole keyboard session across bursts. */
    private int keys,characters; private double activeSeconds,peak;

    public void key(double now) { advance(now); burstKeys++; keys++; }
    public void commit(String text,double now) {
        int count=characters(text); if(count==0) return;
        advance(now); burstCharacters+=count; characters+=count;
        double elapsed=last-burstStart;
        if(elapsed>=3) peak=Math.max(peak,burstCharacters*60/elapsed);
    }
    private void advance(double now) {
        if(!Double.isNaN(last)) {
            double gap=now-last;
            if(gap<=BURST_IDLE_SECONDS) activeSeconds+=Math.max(0,gap);
            else resetBurst();
        }
        if(Double.isNaN(burstStart)) burstStart=now;
        last=Double.isNaN(last)?now:Math.max(now,last);
    }
    public void resetBurst() { burstKeys=0; burstCharacters=0; burstStart=Double.NaN; last=Double.NaN; }
    public void reset() { resetBurst(); keys=0; characters=0; activeSeconds=0; peak=0; }
    /** False once the figures have stopped moving, so nothing needs to refresh them. */
    public boolean moving(double now) { return !Double.isNaN(last) && now-last<BURST_IDLE_SECONDS; }
    /** A pause counts against the burst until the burst itself ends; then the speed holds. */
    public String line(double now,boolean chinese) {
        String speed="—",code="—",rate="—";
        if(!Double.isNaN(burstStart)) {
            double shown=Math.max(last,Math.min(now,last+BURST_IDLE_SECONDS))-burstStart,elapsed=last-burstStart;
            if(shown>=1 && burstCharacters>0) speed=number(burstCharacters*60/shown,0);
            if(burstCharacters>0) code=number((double)burstKeys/burstCharacters,2);
            if(elapsed>=1 && burstKeys>0) rate=number(burstKeys/elapsed,1);
        }
        return chinese?speed+" 字/分 · 码长 "+code+" · 击键 "+rate:speed+" cpm · "+code+" keys/char · "+rate+" keys/s";
    }
    /** Figures of the whole session, or null before anything was typed. */
    public Figures figures() {
        if(characters==0) return null;
        return new Figures(characters,activeSeconds>=1?characters*60/activeSeconds:Double.NaN,peak>0?peak:Double.NaN,
                (double)keys/characters,activeSeconds>=1 && keys>0?keys/activeSeconds:Double.NaN);
    }
    /** What a reader counts as characters: an emoji of several code points is one. */
    static int characters(String text) {
        if(text==null || text.isEmpty()) return 0;
        BreakIterator breaks=BreakIterator.getCharacterInstance(Locale.ROOT); breaks.setText(text);
        int count=0; while(breaks.next()!=BreakIterator.DONE) count++; return count;
    }
    public static String number(double value,int decimals) {
        if(Double.isNaN(value) || Double.isInfinite(value) || value<0) return "—";
        return value>=1e9?String.format(Locale.ROOT,"%.1e",value):String.format(Locale.ROOT,"%."+decimals+"f",value);
    }
    /** The figures as one paragraph to append to a message. */
    public static String sentence(Figures figures,String product,boolean chinese) {
        List<String> parts=new ArrayList<>();
        parts.add(chinese?"共 "+figures.characters+" 字":figures.characters+" characters");
        if(!Double.isNaN(figures.average)) parts.add(chinese?"平均 "+number(figures.average,0)+" 字/分":"avg "+number(figures.average,0)+" cpm");
        if(!Double.isNaN(figures.peak)) parts.add(chinese?"最快 "+number(figures.peak,0)+" 字/分":"peak "+number(figures.peak,0)+" cpm");
        if(!Double.isNaN(figures.codeLength)) parts.add(chinese?"码长 "+number(figures.codeLength,2)+" 触/字":number(figures.codeLength,2)+" keys/char");
        if(!Double.isNaN(figures.keysPerSecond)) parts.add(chinese?"击键 "+number(figures.keysPerSecond,1)+" 触/秒":number(figures.keysPerSecond,1)+" keys/s");
        return "—\n"+String.join(" · ",parts)+"\n"+(chinese?"来自 "+product+" 免费开源输入法":"Sent from "+product+", the free open-source input method");
    }
    /** The figures drawn with emoji, eight cells wide; long values continue on the next row. */
    public static String matrix(Figures figures,String product,boolean chinese) {
        String[] icons={"📝","📊","🚀","⌨️","⏱️"};
        String[] values={String.valueOf(figures.characters),number(figures.average,0),number(figures.peak,0),number(figures.codeLength,2),number(figures.keysPerSecond,1)};
        String edge="⬜⬜⬜⬜⬜⬜⬜⬜"; StringBuilder out=new StringBuilder(chinese?product+" · 免费开源输入法\n":product+" · Free & open source\n");
        out.append(edge).append("\n⬜🆓⌨️⬛⬛⬛⬛⬜\n");
        for(int i=0;i<icons.length;i++) for(int start=0;start<values[i].length();start+=5) {
            out.append("⬜").append(start==0?icons[i]:"↪️");
            for(int cell=start;cell<start+5;cell++) {
                char c=cell<values[i].length()?values[i].charAt(cell):' ';
                out.append(c==' '?"⬛":c>='0' && c<='9'?c+"️⃣":c=='.'?"⏺️":"➖");
            }
            out.append("⬜\n");
        }
        out.append(edge).append('\n').append(chinese?"📝字数 · 📊均速 · 🚀峰速（字/分）\n⌨️码长（键/字）· ⏱️击键（键/秒）":"📝characters · 📊avg · 🚀peak (cpm)\n⌨️keys/char · ⏱️keys/sec");
        return out.append('\n').append(LINK).toString();
    }
}
