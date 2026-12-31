package org.scholay.rimes.core;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collections;
import org.junit.Test;
import static org.junit.Assert.*;

public final class AssociationsTest {
    private static Associations.Index index(String... lines) {
        Arrays.sort(lines,(a,b) -> { byte[] x=a.split("\t")[0].getBytes(StandardCharsets.UTF_8),y=b.split("\t")[0].getBytes(StandardCharsets.UTF_8); return Arrays.compareUnsigned(x,y); });
        return new Associations.Index((String.join("\n",lines)+"\n").getBytes(StandardCharsets.UTF_8));
    }
    @Test public void dictionaryIsFoundByWholeWordThenItsEnd() {
        Associations.Index index=index("谢谢\t大家\t你","谢\t意","大家\t好","家\t人","一\t个");
        assertEquals(5,index.size());
        assertEquals(Arrays.asList("大家","你"),Associations.suggestions("谢谢",index,null));
        assertEquals(Collections.singletonList("好"),Associations.suggestions("非常感谢大家",index,null));
        assertEquals(Collections.singletonList("人"),Associations.suggestions("回家",index,null));
        assertEquals(Collections.emptyList(),Associations.suggestions("你",index,null));
        assertEquals(Collections.emptyList(),Associations.suggestions("谢谢。",index,null));
        assertEquals(Collections.emptyList(),Associations.suggestions("ok",Associations.Index.EMPTY,new Associations.History()));
    }
    @Test public void learnedWordsComeFirstAndOnce() {
        Associations.History history=new Associations.History(); history.record("谢谢","你"); history.record("谢谢","老师"); history.record("谢谢","老师");
        assertEquals(Arrays.asList("老师","你","大家"),Associations.suggestions("谢谢",index("谢谢\t大家\t你"),history));
    }
    @Test public void onlyShortChineseIsLearnedAndTheRecordStaysBounded() {
        Associations.History history=new Associations.History();
        assertFalse(history.record("hello","你")); assertFalse(history.record("你","123")); assertFalse(history.record("你","一二三四五六七八九")); assertTrue(history.isEmpty());
        for(int i=0;i<700;i++) history.record(new String(Character.toChars(0x4E00+i)),"好");
        assertEquals(600,history.save().split("\n").length); assertEquals(Collections.emptyList(),history.next("一"));
        for(int i=0;i<20;i++) history.record("好",new String(Character.toChars(0x5000+i)));
        assertEquals(8,history.next("好").size()); assertTrue(history.next("好").contains(new String(Character.toChars(0x5013))));
    }
    @Test public void savedRecordComesBackAndDamageIsSkipped() {
        Associations.History history=new Associations.History(); history.record("今天","天气"); history.record("今天","天气"); history.record("今天","晚上"); history.record("明天","见");
        String saved=history.save(); assertEquals(saved,Associations.History.load(saved).save());
        assertEquals("明天\t见\t1\n",Associations.History.load("今天\t天气\nabc\t好\t1\n今天\t好\tx\n明天\t见\t1\n").save());
    }
}
