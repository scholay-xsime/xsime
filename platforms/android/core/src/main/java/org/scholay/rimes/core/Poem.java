package org.scholay.rimes.core;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

/** Forms and word cards for the poem plug-in; stored and worded like the shared AIPoem.swift. */
public final class Poem {
    private Poem() {}
    public static final String[] MODES={"improvise","acrosticHead","acrosticTail"},MODE_TITLES={"即兴","藏头","藏尾"};
    public static final int[] LENGTHS={0,4,5,6,7}; public static final String[] LENGTH_TITLES={"不限","四言","五言","六言","七言"};
    public static final int MAX_HIDDEN=16;
    public static final class Pattern {
        public final String id,name,instruction; /** 0 leaves the number of lines open. */ public final int lines;
        public Pattern(String id,String name,String instruction,int lines) { this.id=id; this.name=name; this.instruction=instruction; this.lines=lines; }
    }
    public static final class Card {
        public final String id,name; public final List<String> words;
        public Card(String id,String name,List<String> words) { this.id=id; this.name=name; this.words=Collections.unmodifiableList(new ArrayList<>(words)); }
        /** Words may be separated by spaces, commas or lines. */
        public static List<String> split(String text) { List<String> words=new ArrayList<>(); for(String word:text.split("[\\s,，、;；]+")) if(!word.isEmpty()) words.add(word); return words; }
    }
    public static final List<Pattern> BUILT_IN=Collections.unmodifiableList(Arrays.asList(
        new Pattern("builtin.jueju","绝句","绝句：四句，讲究平仄，偶数句押韵，语言凝练。",4),
        new Pattern("builtin.lushi","律诗","律诗：八句，偶数句押韵，颔联和颈联对仗工整。",8),
        new Pattern("builtin.couplet","对联","对联：上联与下联两句，字数相等，词性相对，平仄相反，上联末字仄声、下联末字平声。",2),
        new Pattern("builtin.modern","现代诗","现代诗：自由分行，不拘平仄，注重意象、节奏和情感。",0)));
    public static final class Library {
        public final List<Pattern> patterns=new ArrayList<>(); public final List<Card> cards=new ArrayList<>();
        public List<Pattern> all() { List<Pattern> all=new ArrayList<>(BUILT_IN); all.addAll(patterns); return all; }
        public String encode() {
            List<Object> forms=new ArrayList<>(),sets=new ArrayList<>();
            for(Pattern item:patterns) { Map<String,Object> value=named(item.id,item.name); value.put("instruction",item.instruction); if(item.lines>0) value.put("lines",item.lines); forms.add(value); }
            for(Card item:cards) { Map<String,Object> value=named(item.id,item.name); value.put("words",new ArrayList<Object>(item.words)); sets.add(value); }
            Map<String,Object> value=new LinkedHashMap<>(); value.put("patterns",forms); value.put("cards",sets); return Json.write(value);
        }
        public static Library decode(String text) {
            Library library=new Library(); if(text==null) return library;
            try {
                Map<String,Object> value=Json.map(Json.parse(text)); List<Object> forms=Json.list(value.get("patterns")),sets=Json.list(value.get("cards"));
                if(forms!=null) for(Object item:forms) { Map<String,Object> map=Json.map(item); library.patterns.add(new Pattern((String)map.get("id"),(String)map.get("name"),(String)map.get("instruction"),map.get("lines") instanceof Number?((Number)map.get("lines")).intValue():0)); }
                if(sets!=null) for(Object item:sets) { Map<String,Object> map=Json.map(item); List<String> words=new ArrayList<>(); for(Object word:Json.list(map.get("words"))) words.add((String)word); library.cards.add(new Card((String)map.get("id"),(String)map.get("name"),words)); }
            } catch(RuntimeException damaged) { return new Library(); }
            return library;
        }
    }
    private static Map<String,Object> named(String id,String name) { Map<String,Object> value=new LinkedHashMap<>(); value.put("id",id); value.put("name",name); return value; }
    public static String newID() { return UUID.randomUUID().toString().toUpperCase(java.util.Locale.ROOT); }

    public static final class Options {
        public String mode="improvise",pattern="builtin.jueju"; public int length=7; public final Set<String> cards=new LinkedHashSet<>();
        public String encode() { Map<String,Object> value=new LinkedHashMap<>(); value.put("mode",mode); value.put("lineLength",length); value.put("patternID",pattern); value.put("cardIDs",new ArrayList<Object>(cards)); return Json.write(value); }
        public static Options decode(String text) {
            Options options=new Options(); if(text==null) return options;
            try {
                Map<String,Object> value=Json.map(Json.parse(text)); Object mode=value.get("mode"),length=value.get("lineLength"),pattern=value.get("patternID"); List<Object> cards=Json.list(value.get("cardIDs"));
                if(Arrays.asList(MODES).contains(mode)) options.mode=(String)mode; if(length instanceof Number) for(int known:LENGTHS) if(known==((Number)length).intValue()) options.length=known;
                if(pattern instanceof String) options.pattern=(String)pattern; if(cards!=null) for(Object card:cards) if(card instanceof String) options.cards.add((String)card);
            } catch(RuntimeException damaged) { return new Options(); }
            return options;
        }
    }
    /** Characters an acrostic hides: no spaces, punctuation or symbols. */
    static List<String> hidden(String source) {
        List<String> hidden=new ArrayList<>(); source.codePoints().filter(Character::isLetterOrDigit).forEach(c -> hidden.add(new String(Character.toChars(c)))); return hidden;
    }
    /** Refuses with a sentence for the person when an acrostic has nothing, or too much, to hide. */
    public static String instruction(String source,Options options,Library library) {
        Pattern pattern=BUILT_IN.get(0); for(Pattern item:library.all()) if(item.id.equals(options.pattern)) pattern=item; List<String> rules=new ArrayList<>();
        if(options.mode.equals("improvise")) { rules.add("即兴创作：以用户文字的主题、情绪或意象为灵感写一首诗，不必逐字保留原文。"); rules.add(pattern.lines>0?"全诗共 "+pattern.lines+" 句。":"句数自定，不超过 12 句。"); }
        else {
            List<String> hidden=hidden(source); boolean head=options.mode.equals("acrosticHead"); if(hidden.isEmpty()) throw new IllegalArgumentException("藏头/藏尾：先写下要藏的字"); if(hidden.size()>MAX_HIDDEN) throw new IllegalArgumentException("最多藏 "+MAX_HIDDEN+" 个字");
            rules.add("藏"+(head?"头":"尾")+"：依次用「"+String.join("",hidden)+"」这 "+hidden.size()+" 个字作为每一句的"+(head?"第一个字":"最后一个字")+"，共 "+hidden.size()+" 句；这些字不得改动、增删或调换顺序。");
        }
        if(options.length>0) rules.add("每句 "+options.length+" 个字（不计标点）。"); if(!pattern.instruction.trim().isEmpty()) rules.add("句式："+pattern.instruction.trim());
        List<String> words=new ArrayList<>(); for(Card card:library.cards) if(options.cards.contains(card.id)) for(String word:card.words) if(!word.trim().isEmpty() && words.size()<40) words.add(word.trim());
        if(!words.isEmpty()) rules.add("尽量自然地融入以下词卡中的词语（不必全部使用）："+String.join("、",words)+"。");
        rules.add("只输出诗的正文：每句单独一行，句末可带标点；不要标题、作者、解释、拼音或引号。");
        StringBuilder text=new StringBuilder("你是一位擅长中文诗词的诗人。请根据用户消息中的文字创作一首诗。要求："); for(int i=0;i<rules.size();i++) text.append('\n').append(i+1).append(". ").append(rules.get(i)); return text.toString();
    }
}
