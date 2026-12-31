package org.scholay.rimes.core;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;

/** A person's own chord map while it is edited or stored, in the file format of the shared Chord.swift. */
public final class ChordDraft {
    public static final int MAX_FILE=2<<20;
    public static final class Mapping {
        public String keys,output; public boolean fragment;
        public Mapping(String keys,String output,boolean fragment) { this.keys=keys; this.output=output; this.fragment=fragment; }
    }
    public String id=UUID.randomUUID().toString(),name="",left="",right=""; public boolean fullPinyin=true,everyBatch;
    public final List<Mapping> mappings=new ArrayList<>();

    /** A copy of the built-in map types exactly what the built-in map types. */
    public static ChordDraft fromBuiltIn(String name) {
        ChordProfile source=ChordProfile.builtIn(); ChordDraft draft=new ChordDraft(); draft.name=name; draft.left=source.leftKeys; draft.right=source.rightKeys; draft.fullPinyin=false;
        for(ChordProfile.Entry entry:source.entries) draft.mappings.add(new Mapping(entry.keys,entry.output,entry.fragment)); return draft;
    }
    public ChordDraft copy() { return decode(encode()); }
    public ChordProfile validated() {
        List<String[]> rows=new ArrayList<>(); for(Mapping mapping:mappings) rows.add(new String[]{mapping.keys,mapping.output,mapping.fragment?"fragment":"syllable"});
        return ChordProfile.custom(id,name,left,right,rows,fullPinyin,everyBatch);
    }
    public Map<String,Object> encode() {
        List<Object> rows=new ArrayList<>(); for(Mapping mapping:mappings) { Map<String,Object> row=new LinkedHashMap<>(); row.put("keys",mapping.keys); row.put("output",mapping.output); row.put("kind",mapping.fragment?"fragment":"syllable"); rows.add(row); }
        Map<String,Object> value=new LinkedHashMap<>(); value.put("formatVersion",1); value.put("id",id); value.put("name",name); value.put("leftKeys",left); value.put("rightKeys",right); value.put("mappings",rows);
        value.put("boundaryPolicy",everyBatch?"legacyBatches":"explicitSyllables"); value.put("outputEncoding",fullPinyin?"fullPinyin":"ziranma"); return value;
    }
    public static ChordDraft decode(Object value) {
        Map<String,Object> map=Json.map(value); Object version=map.get("formatVersion");
        if(!(version instanceof Number) || ((Number)version).doubleValue()!=1 || map.get("nativeSchemeID")!=null) throw new IllegalArgumentException("暂不支持这个并击方案的格式。");
        ChordDraft draft=new ChordDraft(); draft.id=text(map,"id"); draft.name=text(map,"name"); draft.left=text(map,"leftKeys"); draft.right=text(map,"rightKeys");
        List<Object> rows=Json.list(map.get("mappings")); if(rows==null || rows.size()>ChordProfile.MAX_MAPPINGS) throw broken();
        for(Object row:rows) { Map<String,Object> item=Json.map(row); draft.mappings.add(new Mapping(text(item,"keys"),text(item,"output"),choice(item.get("kind"),"fragment","syllable"))); }
        draft.everyBatch=map.get("boundaryPolicy")!=null && choice(map.get("boundaryPolicy"),"legacyBatches","explicitSyllables");
        draft.fullPinyin=map.get("outputEncoding")==null || choice(map.get("outputEncoding"),"fullPinyin","ziranma"); return draft;
    }
    /** An imported map is always a new one; it never replaces a saved map. */
    public static ChordDraft imported(byte[] data) {
        if(data.length>MAX_FILE) throw new IllegalArgumentException("并击方案文件超过 2 MB。");
        ChordDraft draft=decode(Json.parse(new String(data,StandardCharsets.UTF_8))); draft.id=UUID.randomUUID().toString(); draft.validated(); return draft;
    }
    public String export() { validated(); return Json.write(encode())+"\n"; }
    private static IllegalArgumentException broken() { return new IllegalArgumentException("这不是并击方案文件，或者内容不完整。"); }
    private static String text(Map<String,Object> map,String key) { Object value=map.get(key); if(!(value instanceof String)) throw broken(); return (String)value; }
    private static boolean choice(Object value,String yes,String no) { if(yes.equals(value)) return true; if(no.equals(value)) return false; throw broken(); }
}
