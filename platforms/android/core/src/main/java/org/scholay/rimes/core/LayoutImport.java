package org.scholay.rimes.core;

import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.text.Normalizer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import org.yaml.snakeyaml.LoaderOptions;
import org.yaml.snakeyaml.Yaml;
import org.yaml.snakeyaml.constructor.SafeConstructor;

/**
 * Reads keyboard layouts from a layout JSON, or from the keyboard part of a 仓鼠 (Hamster) YAML or ZIP.
 * Same rules as the iPhone's CustomLayoutImportService: nothing in the file is installed or run.
 */
public final class LayoutImport {
    public static final long MAX_ARCHIVE=64L<<20; private static final int MAX_YAML=512<<10,MAX_ENTRIES=512;
    private static final List<String> CONFIGS=Arrays.asList("hamster.yaml","hamster.yml","hamster.custom.yaml","hamster.custom.yml");
    public final List<CustomKeyboardLayout> layouts=new ArrayList<>();
    /** What the reader should know before using them, without repeats. */
    public final Set<String> notes=new LinkedHashSet<>();
    private LayoutImport() {}

    public static LayoutImport inspect(File file,String filename) throws IOException {
        String type=filename.substring(filename.lastIndexOf('.')+1).toLowerCase(Locale.ROOT); LayoutImport result=new LayoutImport();
        if(type.equals("zip")) { if(file.length()>MAX_ARCHIVE) throw bad("ZIP 超过 64 MB。"); result.archive(file); }
        else {
            if(file.length()>MAX_YAML) throw bad("布局文件超过 512 KB。"); byte[] data=Files.readAllBytes(file.toPath());
            if(type.equals("json")) result.layouts.add(CustomKeyboardLayout.imported(data));
            else if(type.equals("yaml") || type.equals("yml")) result.yaml(data);
            else throw bad("请选择布局 JSON、仓鼠 YAML，或含有仓鼠键盘配置的 ZIP。");
        }
        if(result.layouts.isEmpty()) throw bad(result.notes.isEmpty()?"文件里没有可以使用的键盘布局。":"文件里没有可以使用的键盘布局。\n"+String.join("\n",result.notes));
        return result;
    }
    private static IOException bad(String message) { return new IOException(message); }

    private void archive(File file) throws IOException {
        RimeSchemeArchive.checkCentralDirectory(file); List<ZipEntry> configs=new ArrayList<>(); Set<String> paths=new HashSet<>(); long total=0; int count=0;
        try(ZipFile zip=new ZipFile(file)) {
            for(Enumeration<? extends ZipEntry> all=zip.entries();all.hasMoreElements();) {
                ZipEntry entry=all.nextElement(); String path=entry.getName(); RimeSchemeArchive.safePath(path,entry.isDirectory());
                if(!paths.add(Normalizer.normalize(path.replaceAll("/$",""),Normalizer.Form.NFC).toLowerCase(Locale.ROOT))) throw bad("ZIP 含有重复路径。");
                long size=entry.getSize(),compressed=entry.getCompressedSize(); total+=Math.max(0,size);
                if(++count>MAX_ENTRIES || size<0 || compressed<0 || size>32L<<20 || total>128L<<20 || size>Math.max(1,compressed)*100) throw bad("ZIP 的文件数量、大小或压缩比超过限制。");
                if(!entry.isDirectory() && CONFIGS.contains(path.substring(path.lastIndexOf('/')+1).toLowerCase(Locale.ROOT))) configs.add(entry);
            }
            if(configs.isEmpty()) throw bad("压缩包里没有仓鼠键盘的布局。输入方案和词典请在“导入输入方案”中打开。");
            if(configs.size()>8) throw bad("ZIP 中的键盘配置过多，请只保留需要的。");
            for(ZipEntry entry:configs) yaml(RimeSchemeArchive.read(zip,entry,MAX_YAML));
        }
    }
    private void yaml(byte[] data) throws IOException {
        LoaderOptions options=new LoaderOptions(); options.setCodePointLimit(MAX_YAML); options.setNestingDepthLimit(32); options.setMaxAliasesForCollections(30); options.setAllowRecursiveKeys(false); options.setAllowDuplicateKeys(false);
        Object root;
        try { root=new Yaml(new SafeConstructor(options)).load(StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(data)).toString()); }
        catch(RuntimeException | java.nio.charset.CharacterCodingException error) { throw bad("YAML 无法读取，请检查文件是否完整。"); }
        if(!budget(root,0,new int[]{20000})) throw bad("YAML 层级或引用过于复杂。");
        Object keyboards=Json.map(root).get("keyboards"); if(keyboards==null) keyboards=Json.map(Json.map(root).get("patch")).get("keyboards");
        if(keyboards==null) return;
        List<Object> list=Json.list(keyboards); if(list==null || list.size()>12) throw bad("一个文件最多包含 12 套键盘。");
        for(int i=0;i<list.size();i++) {
            Map<String,Object> keyboard=Json.map(list.get(i)); Object title=keyboard.get("name"); String name=title==null || String.valueOf(title).trim().isEmpty()?"布局 "+(i+1):String.valueOf(title).trim();
            if(name.codePointCount(0,name.length())>60) name=name.substring(0,name.offsetByCodePoints(0,60));
            try { convert(keyboard,name); } catch(IllegalArgumentException error) { notes.add("“"+name+"”没有导入："+error.getMessage()); }
        }
    }
    private static boolean budget(Object node,int depth,int[] left) {
        if(depth>32 || --left[0]<0) return false;
        if(node instanceof Map) for(Map.Entry<?,?> item:((Map<?,?>)node).entrySet()) { if(!budget(item.getKey(),depth+1,left) || !budget(item.getValue(),depth+1,left)) return false; }
        else if(node instanceof List) for(Object item:(List<?>)node) if(!budget(item,depth+1,left)) return false;
        return true;
    }
    private static IllegalArgumentException invalid(String message) { return new IllegalArgumentException(message); }
    private static int size(Object value) { List<Object> list=Json.list(value); return list==null?0:list.size(); }
    private static Double percentage(Object value) {
        if(value==null || "available".equals(value)) return null; Object part=Json.map(value).get("percentage"); double number=part instanceof Number?((Number)part).doubleValue():Double.NaN;
        if(!(number>0 && number<=1)) throw invalid("键宽写法不支持。"); return number;
    }
    private void convert(Map<String,Object> keyboard,String name) {
        List<Object> source=Json.list(keyboard.get("rows")); if(source==null || source.isEmpty() || source.size()>6) throw invalid("布局须有 1–6 行。");
        CustomKeyboardLayout layout=new CustomKeyboardLayout(); layout.name=name; int gestures=0,margins=0; boolean landscape=false,layer=false; Set<String> unhandled=new TreeSet<>();
        for(int r=0;r<source.size();r++) {
            List<Object> keys=Json.list(Json.map(source.get(r)).get("keys")); if(keys==null || keys.isEmpty() || keys.size()>16) throw invalid("第 "+(r+1)+" 行须有 1–16 个键。");
            List<CustomKeyboardLayout.Key> converted=new ArrayList<>(); List<Double> widths=new ArrayList<>(); double fixed=0; int flexible=0;
            for(Object item:keys) {
                Map<String,Object> node=Json.map(item); gestures+=size(node.get("swipe"))+size(node.get("callout")); Object width=node.get("width"); Map<String,Object> sides=Json.map(width);
                landscape|=sides.containsKey("landscape"); Double part=percentage(sides.containsKey("portrait")?sides.get("portrait"):width); if(part==null) flexible++; else fixed+=part;
                Object action=node.get("action"); Map<String,Object> actions=Json.map(action); Object text=Json.map(actions.get("character")).get("char"); CustomKeyboardLayout.Key key=null;
                if(text!=null) { String value=String.valueOf(text); if(TypingStats.characters(value)!=1 || value.trim().isEmpty()) throw invalid("只支持一个键一个字符。"); key=new CustomKeyboardLayout.Key(); key.text=value.toLowerCase(Locale.ROOT); }
                else if(actions.containsKey("characterMargin")) margins++;
                else if(actions.get("keyboardType")!=null) { String type=String.valueOf(actions.get("keyboardType")); if(Arrays.asList("123","numeric","numericNineGrid").contains(type)) { key=function(CustomKeyboardLayout.Action.NUMBERS); layer=true; } else unhandled.add("键盘层 "+type); }
                else if("shift".equals(action)) key=function(CustomKeyboardLayout.Action.SHIFT); else if("backspace".equals(action)) key=function(CustomKeyboardLayout.Action.BACKSPACE);
                else if("space".equals(action)) key=function(CustomKeyboardLayout.Action.SPACE); else if("enter".equals(action)) key=function(CustomKeyboardLayout.Action.ENTER);
                else unhandled.add(action instanceof String?(String)action:"自定义动作");
                if(key!=null) { converted.add(key); widths.add(part); }
            }
            if(fixed>1.0001 || flexible>0 && fixed>=1) throw invalid("第 "+(r+1)+" 行宽度超过可用空间。"); if(converted.isEmpty()) throw invalid("第 "+(r+1)+" 行没有可用的按键。");
            for(int i=0;i<converted.size();i++) converted.get(i).width=widths.get(i)==null?(1-fixed)/flexible:widths.get(i);
            layout.rows.add(converted);
        }
        List<CustomKeyboardLayout.Key> all=layout.keys(); int[] letters=new int[26]; double low=Double.MAX_VALUE,high=0;
        for(CustomKeyboardLayout.Key key:all) { low=Math.min(low,key.width); high=Math.max(high,key.width); if(key.text.length()==1 && key.text.charAt(0)>='a' && key.text.charAt(0)<='z') letters[key.text.charAt(0)-'a']++; }
        for(int count:letters) if(count!=1) throw invalid("它不是完整的 26 键字母布局。");
        double scale=Math.min(10,4/high); if(all.size()>80 || low*scale<0.5-0.000001) throw invalid("键宽相差太大。"); for(CustomKeyboardLayout.Key key:all) key.width=Math.max(0.5,Math.min(4,key.width*scale));
        layout.stagger=margins>0; Object insets=keyboard.get("buttonInsets");
        if(insets!=null) { double gap=insets instanceof Number?((Number)insets).doubleValue()*2:inset(insets,"left")+inset(insets,"right"); if(!(gap>=0 && gap<=12)) throw invalid("键间距须为 0–12。"); layout.gap=gap; }
        if(gestures>0) notes.add("“"+name+"”的滑动和长按菜单没有导入。"); if(landscape) notes.add("“"+name+"”按竖屏的宽度导入，横屏自动适应。"); if(layer) notes.add("“"+name+"”的数字键打开犀术IME自己的数字键盘。");
        if(!unhandled.isEmpty()) notes.add("“"+name+"”有不支持的按键："+String.join("、",unhandled)+"。");
        try { layout.validated(); } catch(IllegalArgumentException error) { notes.add("“"+name+"”要补齐后才能使用："+error.getMessage()); }
        layouts.add(layout);
    }
    private static double inset(Object insets,String side) { Object value=Json.map(insets).get(side); return value instanceof Number?((Number)value).doubleValue():0; }
    private static CustomKeyboardLayout.Key function(CustomKeyboardLayout.Action action) { CustomKeyboardLayout.Key key=new CustomKeyboardLayout.Key(); key.action=action; return key; }
}
