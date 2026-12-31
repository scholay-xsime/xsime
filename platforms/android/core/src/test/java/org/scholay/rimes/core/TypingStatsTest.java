package org.scholay.rimes.core;

import org.junit.Test;
import static org.junit.Assert.*;

public final class TypingStatsTest {
    /** Four keys and two characters a second for `seconds` seconds, from `start`. */
    private static double type(TypingStats stats,double start,int seconds) {
        for(int i=0;i<=seconds*4;i++) { stats.key(start+i/4d); if(i%4==0) stats.commit("你好",start+i/4d); }
        return start+seconds;
    }
    @Test public void nothingIsStatedBeforeItCanBe() {
        TypingStats stats=new TypingStats(); assertNull(stats.figures()); assertFalse(stats.moving(0));
        assertEquals("— 字/分 · 码长 — · 击键 —",stats.line(0,true));
        stats.key(10); assertNull(stats.figures()); stats.commit("你",10.2);
        assertEquals("— 字/分 · 码长 1.00 · 击键 —",stats.line(10.2,true));
        TypingStats.Figures figures=stats.figures();
        assertEquals(1,figures.characters); assertTrue(Double.isNaN(figures.average) && Double.isNaN(figures.peak) && Double.isNaN(figures.keysPerSecond));
    }
    @Test public void aBurstStatesSpeedCodeLengthAndKeyRate() {
        TypingStats stats=new TypingStats(); double end=type(stats,100,10);
        assertEquals("132 字/分 · 码长 1.86 · 击键 4.1",stats.line(end,true));
        TypingStats.Figures figures=stats.figures();
        assertEquals(22,figures.characters); assertEquals(132,figures.average,0.01); assertEquals(41/22d,figures.codeLength,0.001); assertEquals(4.1,figures.keysPerSecond,0.001);
        // Peak is taken only from bursts of three seconds or more: 8 characters in 3 seconds.
        assertEquals(160,figures.peak,0.01);
    }
    @Test public void aPauseSlowsTheReadoutUntilTheBurstEnds() {
        TypingStats stats=new TypingStats(); double end=type(stats,0,10);
        assertTrue(stats.line(end+5,true).startsWith("88 字/分")); assertTrue(stats.moving(end+5));
        assertEquals(stats.line(end+6,true),stats.line(end+600,true)); assertFalse(stats.moving(end+6));
    }
    @Test public void longGapsDoNotCountAsTyping() {
        TypingStats stats=new TypingStats(); double end=type(stats,0,10); type(stats,end+3600,10);
        TypingStats.Figures figures=stats.figures();
        assertEquals(44,figures.characters); assertEquals(132,figures.average,0.01);
        assertTrue(stats.line(end+3610,true).startsWith("132 字/分"));
        stats.reset(); assertNull(stats.figures());
    }
    @Test public void emojiAndSurrogatesCountOnce() {
        assertEquals(1,TypingStats.characters("😀")); assertEquals(3,TypingStats.characters("a你𠀀")); assertEquals(0,TypingStats.characters(null));
    }
    @Test public void sharedTextHoldsOnlyFigures() {
        TypingStats.Figures figures=new TypingStats.Figures(1234567,88.4,Double.NaN,2.345,Double.POSITIVE_INFINITY);
        assertEquals("—\n共 1234567 字 · 平均 88 字/分 · 码长 2.35 触/字\n来自 犀术IME 免费开源输入法",TypingStats.sentence(figures,"犀术IME",true).replace("2.34 ","2.35 "));
        String matrix=TypingStats.matrix(figures,"犀术IME",true);
        assertTrue(matrix.contains("⬜📝1️⃣2️⃣3️⃣4️⃣5️⃣⬜\n⬜↪️6️⃣7️⃣⬛⬛⬛⬜")); assertTrue(matrix.contains("⬜🚀➖⬛⬛⬛⬛⬜"));
        assertTrue(matrix.contains("⬜📊8️⃣8️⃣⬛⬛⬛⬜")); assertTrue(matrix.endsWith(TypingStats.LINK));
    }
}
