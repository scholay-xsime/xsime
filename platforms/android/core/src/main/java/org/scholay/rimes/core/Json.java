package org.scholay.rimes.core;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Strict, bounded JSON for files people exchange between phones; objects are Maps, arrays are Lists. */
public final class Json {
    private static final int MAX_DEPTH=32;
    private final String text; private int at;
    private Json(String text) { this.text=text; }
    public static Object parse(String text) {
        Json reader=new Json(text.startsWith("\uFEFF")?text.substring(1):text); Object value=reader.value(0); reader.space();
        if(reader.at!=reader.text.length()) throw reader.error(); return value;
    }
    private IllegalArgumentException error() { return new IllegalArgumentException("JSON 格式不正确（第 "+(at+1)+" 个字符附近）。"); }
    private void space() { while(at<text.length() && " \t\r\n".indexOf(text.charAt(at))>=0) at++; }
    private char peek() { if(at>=text.length()) throw error(); return text.charAt(at); }
    private void expect(char c) { if(peek()!=c) throw error(); at++; }
    private Object value(int depth) {
        if(depth>MAX_DEPTH) throw error(); space(); char c=peek();
        if(c=='{') {
            at++; Map<String,Object> map=new LinkedHashMap<>(); space(); if(peek()=='}') { at++; return map; }
            while(true) {
                space(); String key=string(); space(); expect(':');
                if(map.containsKey(key)) throw error(); map.put(key,value(depth+1)); space();
                if(peek()==',') at++; else { expect('}'); return map; }
            }
        }
        if(c=='[') {
            at++; List<Object> list=new ArrayList<>(); space(); if(peek()==']') { at++; return list; }
            while(true) { list.add(value(depth+1)); space(); if(peek()==',') at++; else { expect(']'); return list; } }
        }
        if(c=='"') return string();
        for(String word:new String[]{"true","false","null"}) if(text.startsWith(word,at)) { at+=word.length(); return word.equals("null")?null:(Object)word.equals("true"); }
        int start=at; while(at<text.length() && "+-.0123456789eE".indexOf(text.charAt(at))>=0) at++;
        String number=text.substring(start,at); if(!number.matches("-?(0|[1-9][0-9]*)(\\.[0-9]+)?([eE][+-]?[0-9]+)?")) throw error();
        double value=Double.parseDouble(number); if(Double.isInfinite(value)) throw error(); return value;
    }
    private String string() {
        expect('"'); StringBuilder out=new StringBuilder();
        while(true) {
            char c=peek(); at++;
            if(c=='"') return out.toString();
            if(c<0x20) throw error();
            if(c!='\\') { out.append(c); continue; }
            char escaped=peek(); at++; int index="\"\\/bfnrt".indexOf(escaped);
            if(index>=0) out.append("\"\\/\b\f\n\r\t".charAt(index));
            else if(escaped=='u' && at+4<=text.length() && text.substring(at,at+4).matches("[0-9a-fA-F]{4}")) { out.append((char)Integer.parseInt(text.substring(at,at+4),16)); at+=4; }
            else throw error();
        }
    }
    /** Two-space indentation and sorted names, like the iPhone's exported files. */
    public static String write(Object value) { StringBuilder out=new StringBuilder(); write(out,value,0); return out.toString(); }
    private static void write(StringBuilder out,Object value,int depth) {
        if(value instanceof Map) {
            Map<String,Object> sorted=new TreeMap<>(); for(Map.Entry<?,?> item:((Map<?,?>)value).entrySet()) sorted.put((String)item.getKey(),item.getValue());
            if(sorted.isEmpty()) { out.append("{}"); return; }
            out.append('{'); String comma="";
            for(Map.Entry<String,Object> item:sorted.entrySet()) { out.append(comma); line(out,depth+1); quote(out,item.getKey()); out.append(" : "); write(out,item.getValue(),depth+1); comma=","; }
            line(out,depth); out.append('}');
        } else if(value instanceof List) {
            List<?> list=(List<?>)value; if(list.isEmpty()) { out.append("[]"); return; }
            out.append('['); String comma=""; for(Object item:list) { out.append(comma); line(out,depth+1); write(out,item,depth+1); comma=","; }
            line(out,depth); out.append(']');
        } else if(value instanceof Number) {
            double number=((Number)value).doubleValue(); if(Double.isNaN(number) || Double.isInfinite(number)) throw new IllegalArgumentException("Not a JSON number");
            out.append(number==Math.rint(number) && Math.abs(number)<1e15?String.valueOf((long)number):String.valueOf(number));
        } else if(value==null || value instanceof Boolean) out.append(value);
        else quote(out,(String)value);
    }
    private static void line(StringBuilder out,int depth) { out.append('\n'); for(int i=0;i<depth;i++) out.append("  "); }
    private static void quote(StringBuilder out,String value) {
        out.append('"');
        for(char c:value.toCharArray()) {
            int index="\"\\\b\f\n\r\t".indexOf(c);
            if(index>=0) out.append('\\').append("\"\\bfnrt".charAt(index)); else if(c<0x20) out.append(String.format("\\u%04x",(int)c)); else out.append(c);
        }
        out.append('"');
    }
    @SuppressWarnings("unchecked") public static Map<String,Object> map(Object value) { return value instanceof Map?(Map<String,Object>)value:Collections.emptyMap(); }
    @SuppressWarnings("unchecked") public static List<Object> list(Object value) { return value instanceof List?(List<Object>)value:null; }
}
