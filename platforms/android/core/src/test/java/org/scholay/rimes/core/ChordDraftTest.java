package org.scholay.rimes.core;

import java.nio.charset.StandardCharsets;
import java.util.List;
import org.junit.Test;
import static org.junit.Assert.*;

public final class ChordDraftTest {
    private interface Work { void run(); }
    private static void refused(String part,Work work) { try { work.run(); } catch(IllegalArgumentException error) { assertTrue(error.getMessage(),error.getMessage().contains(part)); return; } fail(part); }
    private static ChordDraft small() { ChordDraft draft=new ChordDraft(); draft.name="小方案"; draft.left="asd"; draft.right="jkl"; draft.mappings.add(new ChordDraft.Mapping("as","n",true)); draft.mappings.add(new ChordDraft.Mapping("jk","ao",true)); draft.mappings.add(new ChordDraft.Mapping("dl","zhuang",false)); return draft; }
    private static String type(ChordProfile profile,String left,String right) {
        ChordGesture gesture=new ChordGesture(profile); ChordProfile.Resolution result=null; int id=0;
        for(String hand:new String[]{left,right}) if(!hand.isEmpty()) { gesture.begin(++id,hand.charAt(0)); gesture.move(id,hand.charAt(hand.length()-1)); }
        for(int i=1;i<=id;i++) result=gesture.end(i,null); return result==null?null:result.input;
    }
    @Test public void aCopyOfTheBuiltInMapTypesTheSame() {
        ChordProfile built=ChordProfile.builtIn(),copy=ChordDraft.imported(ChordDraft.fromBuiltIn("副本").export().getBytes(StandardCharsets.UTF_8)).validated();
        assertEquals(built.entries.size(),copy.entries.size()); for(int keys:built.combinations) assertEquals(built.resolve(keys),copy.resolve(keys));
        ChordGesture slide=new ChordGesture(built); slide.begin(1,'t'); slide.move(1,'y'); assertEquals("ting",slide.preview().combined);
        ChordGesture plain=new ChordGesture(copy); plain.begin(1,'t'); plain.move(1,'y'); assertEquals("The directional slides stay with the built-in map","t",plain.preview().combined);
    }
    @Test public void fullPinyinSeparatesSyllablesAsOnTheIPhone() {
        ChordDraft draft=small().copy(); ChordProfile profile=draft.validated(); assertEquals("zhuang'",type(profile,"d","l")); assertEquals("n",type(profile,"as","")); assertEquals("nao'",type(profile,"as","jk")); assertEquals("a",type(profile,"a",""));
        draft.everyBatch=true; assertEquals("n'",type(draft.validated(),"as","")); draft.fullPinyin=false; assertEquals("nk",type(draft.validated(),"as","jk"));
    }
    @Test public void filesFromTheIPhoneAreRead() {
        String file="{\"mappings\":[{\"output\":\"qing\",\"kind\":\"syllable\",\"keys\":\"qy\"}],\"formatVersion\":1,\"leftKeys\":\"q\",\"rightKeys\":\"y\",\"id\":\"builtin.flyyao\",\"name\":\"x\"}";
        ChordDraft draft=ChordDraft.imported(file.getBytes(StandardCharsets.UTF_8)); assertTrue(draft.fullPinyin); assertFalse("Missing means by kind",draft.everyBatch); assertNotEquals("builtin.flyyao",draft.id); assertEquals("qing'",type(draft.validated(),"q","y"));
        refused("不完整",() -> ChordDraft.imported(file.replace("\"syllable\"","\"word\"").getBytes(StandardCharsets.UTF_8))); refused("格式",() -> ChordDraft.imported(file.replace("Version\":1","Version\":2").getBytes(StandardCharsets.UTF_8)));
    }
    @Test public void unreachableMapsAreRefused() {
        refused("重复",() -> { ChordDraft d=small(); d.mappings.add(new ChordDraft.Mapping("sa","m",true)); d.validated(); });
        refused("打不出来",() -> { ChordDraft d=small(); d.mappings.add(new ChordDraft.Mapping("asd","m",true)); d.validated(); });
        refused("打不出来",() -> { ChordDraft d=small(); d.mappings.add(new ChordDraft.Mapping("aq","m",true)); d.validated(); });
        refused("左右手",() -> { ChordDraft d=small(); d.right="ajk"; d.validated(); }); refused("名称",() -> { ChordDraft d=small(); d.name=" "; d.validated(); });
        refused("可用的拼音",() -> { ChordDraft d=small(); d.fullPinyin=false; d.mappings.get(2).output="zhu1"; d.validated(); }); refused("映射",() -> { ChordDraft d=small(); d.mappings.clear(); d.validated(); });
    }
    @Test public void unevenHandsStillFit() {
        ChordDraft draft=small(); draft.left="qwertyuiop"; draft.right="asdfghjkl"; draft.mappings.clear(); draft.mappings.add(new ChordDraft.Mapping("qa","a",false)); ChordProfile profile=draft.validated();
        List<ChordLayout.Key> keys=ChordLayout.keys(360,true,profile); assertEquals(21,keys.size());
        for(ChordLayout.Key a:keys) { assertTrue(a.x>=0 && a.x+a.width<=360.01f && a.y+a.height<=ChordLayout.height(360,true,profile)+0.01f); for(ChordLayout.Key b:keys) if(a!=b) assertFalse(a.x<b.x+b.width-0.01f && b.x<a.x+a.width-0.01f && a.y<b.y+b.height-0.01f && b.y<a.y+a.height-0.01f); }
    }
}
