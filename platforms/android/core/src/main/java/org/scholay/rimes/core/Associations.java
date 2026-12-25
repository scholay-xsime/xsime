package org.scholay.rimes.core;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** Words that usually follow a committed word: learned on this phone first, then from the bundled dictionary. */
public final class Associations {
    public static final int LIMIT=12;
    private Associations() {}

    /** `word TAB next TAB next…`, one word per line, sorted by UTF-8 bytes; looked up without expanding the text. */
    public static final class Index {
        public static final Index EMPTY=new Index(new byte[0]);
        private final byte[] bytes; private final int[] starts;
        public Index(byte[] data) {
            bytes=data; int[] found=new int[1024]; int count=0,start=0;
            for(int i=0;i<=data.length;i++) if(i==data.length || data[i]=='\n') {
                if(i>start) { if(count==found.length) found=Arrays.copyOf(found,count*2); found[count++]=start; }
                start=i+1;
            }
            starts=Arrays.copyOf(found,count);
        }
        public int size() { return starts.length; }
        List<String> next(String word) {
            byte[] target=word.getBytes(StandardCharsets.UTF_8); int low=0,high=starts.length-1;
            while(target.length>0 && low<=high) {
                int middle=(low+high)>>>1,order=compare(starts[middle],target);
                if(order==0) {
                    int from=starts[middle]+target.length,to=from; while(to<bytes.length && bytes[to]!='\n') to++;
                    if(from>=to) return Collections.emptyList();
                    return Arrays.asList(new String(bytes,from+1,to-from-1,StandardCharsets.UTF_8).split("\t"));
                }
                if(order<0) low=middle+1; else high=middle-1;
            }
            return Collections.emptyList();
        }
        private int compare(int start,byte[] target) {
            for(int i=0;;i++) {
                boolean end=start+i>=bytes.length || bytes[start+i]=='\t' || bytes[start+i]=='\n';
                if(i==target.length) return end?0:1;
                if(end) return -1;
                int order=(bytes[start+i]&255)-(target[i]&255); if(order!=0) return order;
            }
        }
    }

    /** Next words learned on this phone, bounded so that it cannot grow without limit. */
    public static final class History {
        static final int MAX_WORDS=600,MAX_NEXT=8,MAX_LENGTH=8;
        private static final class Entry { final Map<String,Integer> next=new HashMap<>(); long used; }
        private final Map<String,Entry> words=new HashMap<>(); private long clock;
        public boolean isEmpty() { return words.isEmpty(); }
        public boolean record(String previous,String word) {
            if(!chinese(previous) || !chinese(word) || length(previous)>MAX_LENGTH || length(word)>MAX_LENGTH) return false;
            Entry entry=words.computeIfAbsent(previous,key -> new Entry()); entry.used=++clock; entry.next.merge(word,1,Integer::sum);
            if(entry.next.size()>MAX_NEXT) {
                List<String> order=sorted(entry); if(order.get(order.size()-1).equals(word)) entry.next.remove(order.get(order.size()-2)); else entry.next.remove(order.get(order.size()-1));
            }
            if(words.size()>MAX_WORDS) {
                String oldest=null; for(Map.Entry<String,Entry> item:words.entrySet()) if(oldest==null || item.getValue().used<words.get(oldest).used) oldest=item.getKey();
                words.remove(oldest);
            }
            return true;
        }
        List<String> next(String word) { Entry entry=words.get(word); return entry==null?Collections.emptyList():sorted(entry); }
        private static List<String> sorted(Entry entry) {
            List<String> order=new ArrayList<>(entry.next.keySet());
            order.sort((a,b) -> { int count=entry.next.get(b)-entry.next.get(a); return count!=0?count:a.compareTo(b); }); return order;
        }
        /** One line per word, oldest first: the word, then each next word and its count. */
        public String save() {
            List<Map.Entry<String,Entry>> order=new ArrayList<>(words.entrySet()); order.sort((a,b) -> Long.compare(a.getValue().used,b.getValue().used));
            StringBuilder out=new StringBuilder();
            for(Map.Entry<String,Entry> item:order) {
                out.append(item.getKey()); for(String next:sorted(item.getValue())) out.append('\t').append(next).append('\t').append(item.getValue().next.get(next)); out.append('\n');
            }
            return out.toString();
        }
        /** Damaged lines are left out instead of losing the rest. */
        public static History load(String text) {
            History history=new History();
            for(String line:text.split("\n")) {
                String[] fields=line.split("\t"); if(fields.length<3 || fields.length%2==0 || !chinese(fields[0]) || length(fields[0])>MAX_LENGTH) continue;
                Entry entry=new Entry();
                for(int i=1;i<fields.length && entry.next.size()<MAX_NEXT;i+=2) try {
                    int count=Integer.parseInt(fields[i+1]); if(count>0 && chinese(fields[i]) && length(fields[i])<=MAX_LENGTH) entry.next.put(fields[i],count);
                } catch(NumberFormatException damaged) { /* Skip this pair. */ }
                if(!entry.next.isEmpty() && history.words.size()<MAX_WORDS) { entry.used=++history.clock; history.words.put(fields[0],entry); }
            }
            return history;
        }
    }

    public static boolean chinese(String text) {
        return text!=null && !text.isEmpty() && text.codePoints().allMatch(c -> c>=0x3400 && c<=0x9FFF || c>=0xF900 && c<=0xFAFF);
    }
    private static int length(String text) { return text.codePointCount(0,text.length()); }
    /** Tries the whole commit (up to four characters), then its last two, then its last one. */
    public static List<String> suggestions(String text,Index index,History history) {
        int start=text.length(); while(start>0 && chinese(text.substring(start-1,start))) start--;
        String word=text.substring(start); if(word.isEmpty()) return Collections.emptyList();
        Set<String> keys=new LinkedHashSet<>(); if(word.length()<=4) keys.add(word);
        for(int length=2;length>0;length--) keys.add(word.substring(Math.max(0,word.length()-length)));
        for(String key:keys) {
            Set<String> found=new LinkedHashSet<>(history==null?Collections.emptyList():history.next(key)); found.addAll(index.next(key));
            if(!found.isEmpty()) return new ArrayList<>(found).subList(0,Math.min(LIMIT,found.size()));
        }
        return Collections.emptyList();
    }
}
