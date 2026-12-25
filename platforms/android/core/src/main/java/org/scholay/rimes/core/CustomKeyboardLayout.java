package org.scholay.rimes.core;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.UUID;

/**
 * A person's own arrangement of the ordinary letter keyboard. The file format, its limits and its
 * geometry are the iPhone's (Shared/Sources/RimesCore/CustomKeyboardLayout.swift), so one file works
 * on both. Drafts may be incomplete; only validated() layouts are used by the keyboard.
 */
public final class CustomKeyboardLayout {
    public enum Action {
        CHARACTER("character","字母","＋"), SPACE("space","空格","空格"), BACKSPACE("backspace","删除","⌫"), ENTER("enter","回车","换行"),
        SHIFT("shift","大写切换","⇧"), NUMBERS("numbers","数字切换","123"), LANGUAGE("language","中英切换","中 / 英"), EMOJI("emoji","表情","☺"), BUFFER("buffer","缓冲区","缓冲区");
        public final String id,title,cap;
        Action(String id,String title,String cap) { this.id=id; this.title=title; this.cap=cap; }
        static Action named(Object id) { for(Action action:values()) if(action.id.equals(id)) return action; throw invalid("布局含有不支持的按键："+id+"。"); }
    }
    public static final class Key {
        public String id,text; public Action action; public double width;
        public Key(String id,Action action,String text,double width) { this.id=id; this.action=action; this.text=text; this.width=width; }
        public Key() { this(UUID.randomUUID().toString(),Action.CHARACTER,"",1); }
        public boolean empty() { return action==Action.CHARACTER && text.isEmpty(); }
        public String label() { return action==Action.CHARACTER && !text.isEmpty()?text.toUpperCase(java.util.Locale.ROOT):action.cap; }
    }
    public static final class Frame {
        public final Key key; public final float x,y,width,height;
        Frame(Key key,double x,double y,double width,double height) { this.key=key; this.x=(float)x; this.y=(float)y; this.width=(float)width; this.height=(float)height; }
    }
    public static final int MAX_FILE=262144;
    public String id=UUID.randomUUID().toString(),name=""; public List<List<Key>> rows=new ArrayList<>();
    public double keyHeight=46,gap=6,padding=6,splitGap=14; public boolean split,stagger=true;

    private static IllegalArgumentException invalid(String message) { return new IllegalArgumentException(message); }
    private static final String LETTERS="abcdefghijklmnopqrstuvwxyz";
    private static final Set<String> FIELDS=new HashSet<>(Arrays.asList("formatVersion","id","name","rows","metrics")),
            KEY_FIELDS=new HashSet<>(Arrays.asList("id","action","text","width")),METRICS=new HashSet<>(Arrays.asList("keyHeight","gap","padding","splitGap","split","stagger"));

    // MARK: Templates
    public static List<CustomKeyboardLayout> templates() {
        List<CustomKeyboardLayout> all=new ArrayList<>();
        for(String[] value:new String[][]{{"qwerty","26 键 · 经典"},{"orthogonal","26 键 · 正交"},{"split","26 键 · 分体"}}) {
            CustomKeyboardLayout layout=new CustomKeyboardLayout(); layout.id="rimes."+value[0]; layout.name=value[1]; layout.split=value[0].equals("split"); layout.stagger=value[0].equals("qwerty");
            for(String row:new String[]{"qwertyuiop","asdfghjkl","zxcvbnm"}) { List<Key> keys=new ArrayList<>(); for(char c:row.toCharArray()) keys.add(new Key(value[0]+"."+c,Action.CHARACTER,String.valueOf(c),1)); layout.rows.add(keys); }
            List<Key> keys=new ArrayList<>();
            for(Action action:new Action[]{Action.NUMBERS,Action.SHIFT,Action.BUFFER,Action.LANGUAGE,Action.SPACE,Action.BACKSPACE,Action.ENTER}) keys.add(new Key(value[0]+"."+action.id,action,"",action==Action.SPACE?2.8:1));
            layout.rows.add(keys); all.add(layout);
        }
        return all;
    }
    public CustomKeyboardLayout copy() { return decode(encode()); }
    public List<Key> keys() { List<Key> all=new ArrayList<>(); for(List<Key> row:rows) all.addAll(row); return all; }

    // MARK: Files
    public Map<String,Object> encode() {
        List<Object> encoded=new ArrayList<>();
        for(List<Key> row:rows) { List<Object> keys=new ArrayList<>(); for(Key key:row) { Map<String,Object> item=new LinkedHashMap<>(); item.put("id",key.id); item.put("action",key.action.id); item.put("text",key.text); item.put("width",key.width); keys.add(item); } encoded.add(keys); }
        Map<String,Object> metrics=new LinkedHashMap<>(); metrics.put("keyHeight",keyHeight); metrics.put("gap",gap); metrics.put("padding",padding); metrics.put("splitGap",splitGap); metrics.put("split",split); metrics.put("stagger",stagger);
        Map<String,Object> value=new LinkedHashMap<>(); value.put("formatVersion",1); value.put("id",id); value.put("name",name); value.put("rows",encoded); value.put("metrics",metrics); return value;
    }
    /** Reads the exact format; unknown fields are refused rather than dropped in silence. */
    public static CustomKeyboardLayout decode(Object value) {
        Map<String,Object> map=fields(value,FIELDS); if(number(map,"formatVersion")!=1) throw invalid("暂不支持这个布局格式版本。");
        CustomKeyboardLayout layout=new CustomKeyboardLayout(); layout.id=string(map,"id"); layout.name=string(map,"name");
        for(Object row:array(map.get("rows"))) {
            List<Key> keys=new ArrayList<>();
            for(Object item:array(row)) { Map<String,Object> key=fields(item,KEY_FIELDS); keys.add(new Key(string(key,"id"),Action.named(key.get("action")),string(key,"text"),number(key,"width"))); }
            layout.rows.add(keys);
        }
        Map<String,Object> metrics=fields(map.get("metrics"),METRICS); layout.keyHeight=number(metrics,"keyHeight"); layout.gap=number(metrics,"gap"); layout.padding=number(metrics,"padding");
        layout.splitGap=number(metrics,"splitGap"); layout.split=flag(metrics,"split"); layout.stagger=flag(metrics,"stagger"); return layout;
    }
    /** A file someone chose. It always becomes a new layout and never replaces a saved one. */
    public static CustomKeyboardLayout imported(byte[] data) {
        if(data.length>MAX_FILE) throw invalid("布局文件超过 256 KB，请只导入键位配置 JSON。");
        Map<String,Object> map=Json.map(Json.parse(new String(data,StandardCharsets.UTF_8)));
        CustomKeyboardLayout layout;
        if(map.get("formatVersion")!=null) layout=decode(map);
        else if(map.get("version")!=null) layout=prototype(map);
        else throw invalid("这不是键位布局文件。输入方案的压缩包请在“导入输入方案”中打开。");
        layout.validated(); layout.id=UUID.randomUUID().toString(); return layout;
    }
    public String export() { return Json.write(validated().encode())+"\n"; }

    private static Map<String,Object> fields(Object value,Set<String> allowed) {
        if(!(value instanceof Map)) throw invalid("布局文件的结构不正确。"); Map<String,Object> map=Json.map(value);
        Set<String> unknown=new TreeSet<>(map.keySet()); unknown.removeAll(allowed); if(!unknown.isEmpty()) throw invalid("布局含有不支持的字段："+String.join("、",unknown)+"。"); return map;
    }
    private static List<Object> array(Object value) { List<Object> list=Json.list(value); if(list==null) throw invalid("布局文件的结构不正确。"); return list; }
    private static String string(Map<String,Object> map,String key) { Object value=map.get(key); if(!(value instanceof String)) throw invalid("布局缺少字段："+key+"。"); return (String)value; }
    private static double number(Map<String,Object> map,String key) { Object value=map.get(key); if(!(value instanceof Number)) throw invalid("布局缺少字段："+key+"。"); return ((Number)value).doubleValue(); }
    private static boolean flag(Map<String,Object> map,String key) { Object value=map.get(key); if(!(value instanceof Boolean)) throw invalid("布局缺少字段："+key+"。"); return (Boolean)value; }

    /** The older design-page format, which the iPhone also reads. */
    private static CustomKeyboardLayout prototype(Map<String,Object> map) {
        fields(map,new HashSet<>(Arrays.asList("version","name","template","grouped","rows","functions","settings","prototypeOnly","exportedAt","coordinateUnit","previewWidth")));
        if(number(map,"version")!=1) throw invalid("暂不支持这个布局格式版本。");
        if(flag(map,"grouped")) throw invalid("多个字母共用一个键的布局还不能使用。");
        if(map.get("coordinateUnit")!=null && !"pt".equals(map.get("coordinateUnit"))) throw invalid("布局的坐标单位须为 pt。");
        CustomKeyboardLayout layout=new CustomKeyboardLayout(); layout.name=string(map,"name"); string(map,"template");
        List<Object> rows=new ArrayList<>(array(map.get("rows"))),functions=array(map.get("functions")); if(!functions.isEmpty()) rows.add(functions);
        for(Object row:rows) { List<Key> keys=new ArrayList<>(); for(Object slot:array(row)) keys.add(slot(slot)); layout.rows.add(keys); }
        Map<String,Object> settings=fields(map.get("settings"),new HashSet<>(Arrays.asList("height","gap","padding","splitGap","split","stagger")));
        layout.keyHeight=number(settings,"height"); layout.gap=number(settings,"gap"); layout.padding=number(settings,"padding"); layout.splitGap=number(settings,"splitGap"); layout.split=flag(settings,"split"); layout.stagger=flag(settings,"stagger");
        return layout;
    }
    private static Key slot(Object value) {
        String id=UUID.randomUUID().toString(),token; double width=1;
        if(value instanceof String) token=(String)value;
        else { Map<String,Object> map=fields(value,new HashSet<>(Arrays.asList("id","key","width"))); id=string(map,"id"); if(map.get("key")==null) throw invalid("布局里还有空白槽位，请分配键位后再导出。"); token=string(map,"key"); width=number(map,"width"); }
        if(token.startsWith("group:")) throw invalid("多个字母共用一个键的布局还不能使用。");
        if(token.equals("fn:comma") || token.equals("fn:period")) return new Key(id,Action.CHARACTER,token.equals("fn:comma")?"，":"。",width);
        if(!token.startsWith("fn:")) return new Key(id,Action.CHARACTER,token,width);
        String name=token.substring(3); Action action=Action.named(name.equals("return")?"enter":name); if(action==Action.CHARACTER) throw invalid("布局含有不支持的按键："+token+"。");
        return new Key(id,action,"",width);
    }

    // MARK: Checks
    /** What a saved draft must satisfy even while keys are still missing. */
    public boolean safeDraft() {
        Set<String> ids=new HashSet<>(); int count=0;
        if(id.isEmpty() || id.length()>128 || name.codePointCount(0,name.length())>60 || rows.isEmpty() || rows.size()>6) return false;
        for(List<Key> row:rows) {
            if(row.isEmpty() || row.size()>16) return false; count+=row.size();
            for(Key key:row) if(key.id.isEmpty() || key.id.length()>128 || !ids.add(key.id) || key.text.length()>16 || !within(key.width,0.5,4)) return false;
        }
        return count<=80 && within(keyHeight,30,72) && within(gap,0,12) && within(padding,0,28) && within(splitGap,0,60);
    }
    private static boolean within(double value,double low,double high) { return value>=low && value<=high; }
    public CustomKeyboardLayout validated() {
        if(id.trim().isEmpty() || id.length()>128) throw invalid("布局标识不能为空，且不能超过 128 个字符。");
        if(name.trim().isEmpty() || name.codePointCount(0,name.length())>60) throw invalid("布局名称须为 1–60 个字符。");
        measure("键高",keyHeight,30,72); measure("键间距",gap,0,12); measure("边距",padding,0,28); measure("分区间距",splitGap,0,60);
        List<Key> all=keys(); boolean counts=!rows.isEmpty() && rows.size()<=6 && all.size()<=80; for(List<Key> row:rows) counts&=!row.isEmpty() && row.size()<=16;
        if(!counts) throw invalid("布局须有 1–6 行，每行 1–16 键，总数不超过 80 键。");
        Set<String> ids=new HashSet<>(); Set<Action> functions=new HashSet<>(); int[] letters=new int[26];
        for(Key key:all) {
            if(key.id.isEmpty() || key.id.length()>128 || !ids.add(key.id)) throw invalid("每个键位须有独立且非空的标识。");
            if(!within(key.width,0.5,4)) throw invalid("单键宽度比例须为 0.5–4。");
            if(key.action!=Action.CHARACTER) {
                if(!key.text.isEmpty()) throw invalid("功能键不能附带字符输入。");
                if(!functions.add(key.action)) throw invalid("功能键“"+key.label()+"”不能重复。"); continue;
            }
            if(key.text.isEmpty()) throw invalid("仍有空白槽位，请分配键位后再使用。");
            if(TypingStats.characters(key.text)!=1) throw invalid("一个键只能放一个字符。");
            if(key.text.codePoints().anyMatch(c -> Character.isWhitespace(c) || Character.isISOControl(c) || Character.isSpaceChar(c))) throw invalid("字符键不能是空白，请使用对应功能键。");
            char c=key.text.charAt(0); if(key.text.length()==1 && c>='A' && c<='Z') throw invalid("字母键请使用小写 a–z；大写输入由大写键控制。");
            if(key.text.length()==1 && c>='a' && c<='z') letters[c-'a']++;
        }
        StringBuilder missing=new StringBuilder(),twice=new StringBuilder(); for(int i=0;i<26;i++) if(letters[i]!=1) (letters[i]==0?missing:twice).append(' ').append(LETTERS.charAt(i));
        if(missing.length()>0) throw invalid("缺少字母键："+missing.substring(1)+"。");
        if(twice.length()>0) throw invalid("字母键不能重复："+twice.substring(1)+"。");
        for(Action action:new Action[]{Action.SPACE,Action.BACKSPACE,Action.ENTER,Action.NUMBERS,Action.LANGUAGE}) if(!functions.contains(action)) throw invalid("缺少必要功能键："+action.cap+"。");
        for(Frame frame:geometry(310,false)) if(frame.width<12) throw invalid("部分键位在窄屏上过窄，请减少槽位或间距，或调整单键宽度。");
        return this;
    }
    private static void measure(String name,double value,int low,int high) { if(!within(value,low,high)) throw invalid(name+"须为 "+low+"–"+high+"。"); }

    // MARK: Geometry, shared by the preview and the keyboard
    private static double bounded(double value,double low,double high) { return Math.min(high,Math.max(low,Double.isNaN(value)?low:value)); }
    private static double weight(List<Key> keys) { double sum=0; for(Key key:keys) sum+=bounded(key.width,0.5,4); return sum; }
    private static boolean functionRow(List<Key> row) { for(Key key:row) if(key.action==Action.CHARACTER) return false; return true; }
    private List<List<Key>> halves(List<Key> row) {
        if(!split || row.size()<2) return Arrays.asList(row); int pivot=(row.size()+1)/2; return Arrays.asList(row.subList(0,pivot),row.subList(pivot,row.size()));
    }
    public float height(boolean landscape) { double key=bounded(keyHeight,30,72)*(landscape?0.78:1); return (float)(2*bounded(padding,0,28)+rows.size()*key+Math.max(0,rows.size()-1)*bounded(gap,0,12)); }
    public List<Frame> geometry(double width,boolean landscape) {
        List<Frame> frames=new ArrayList<>(); if(!(width>0) || rows.isEmpty()) return frames;
        double edge=Math.min(bounded(padding,0,28),width/4),available=width-edge*2; int count=1; for(List<Key> row:rows) count=Math.max(count,row.size());
        double between=Math.min(bounded(gap,0,12),available/(count*2)),middle=Math.min(bounded(splitGap,0,60),available/3),height=bounded(keyHeight,30,72)*(landscape?0.78:1),unit=Double.MAX_VALUE;
        for(List<Key> row:rows) if(!row.isEmpty() && !functionRow(row)) for(List<Key> half:halves(row)) unit=Math.min(unit,Math.max(0,(split && row.size()>1?(available-middle)/2:available)-(half.size()-1)*between)/weight(half));
        for(int r=0;r<rows.size();r++) {
            List<Key> row=rows.get(r); if(row.isEmpty()) continue; boolean functions=functionRow(row); List<List<Key>> groups=functions?Arrays.asList(row):halves(row);
            for(int side=0;side<groups.size();side++) {
                List<Key> group=groups.get(side); double space=groups.size()==2?(available-middle)/2:available,scale=functions?Math.max(0,available-(row.size()-1)*between)/weight(row):unit;
                double occupied=weight(group)*scale+(group.size()-1)*between,x=edge+side*(space+middle)+(!functions && stagger?Math.max(0,space-occupied)/2:0);
                for(Key key:group) { double w=bounded(key.width,0.5,4)*scale; frames.add(new Frame(key,x,edge+r*(height+between),w,height)); x+=w+between; }
            }
        }
        return frames;
    }
    /** The same frames as native keyboard keys: caps where they are drawn, touch cells reaching half-way to the neighbours. */
    public List<KeyboardLayout.Key> keyboard(float width,boolean landscape) {
        List<Frame> frames=geometry(width,landscape); List<KeyboardLayout.Key> keys=new ArrayList<>(); float total=height(landscape),half=(float)Math.min(bounded(gap,0,12),width)/2;
        for(int i=0;i<frames.size();i++) {
            Frame frame=frames.get(i); boolean first=i==0 || frames.get(i-1).y!=frame.y,last=i==frames.size()-1 || frames.get(i+1).y!=frame.y;
            float left=first?frame.x-half:(frames.get(i-1).x+frames.get(i-1).width+frame.x)/2,right=last?frame.x+frame.width+half:(frame.x+frame.width+frames.get(i+1).x)/2;
            // A wide middle gap stays quiet instead of stretching the two keys beside it.
            if(!first && frame.x-left>half+0.01f) left=frame.x-half; if(!last && right-frame.x-frame.width>half+0.01f) right=frame.x+frame.width+half;
            float top=frame.y==frames.get(0).y?0:frame.y-half,bottom=frame.y==frames.get(frames.size()-1).y?total:frame.y+frame.height+half; left=Math.max(0,left); right=Math.min(width,right);
            KeyboardLayout.Action action; switch(frame.key.action) {
                case SPACE:action=KeyboardLayout.Action.SPACE;break; case BACKSPACE:action=KeyboardLayout.Action.DELETE;break; case ENTER:action=KeyboardLayout.Action.RETURN;break;
                case SHIFT:action=KeyboardLayout.Action.SHIFT;break; case NUMBERS:action=KeyboardLayout.Action.NUMBERS;break; case LANGUAGE:action=KeyboardLayout.Action.LANGUAGE;break;
                case EMOJI:action=KeyboardLayout.Action.EMOJI;break; case BUFFER:action=KeyboardLayout.Action.BUFFER;break; default:action=KeyboardLayout.Action.TEXT;
            }
            keys.add(new KeyboardLayout.Key(action,frame.key.text,left,top,right-left,bottom-top,frame.x,frame.y,frame.width,frame.height));
        }
        return java.util.Collections.unmodifiableList(keys);
    }
}
