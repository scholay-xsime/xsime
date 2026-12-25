package org.scholay.rimes.core;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;
import org.junit.Test;
import static org.junit.Assert.*;

public final class CustomKeyboardLayoutTest {
    private interface Work { void run() throws Exception; }
    private static void refused(String part,Work work) {
        try { work.run(); } catch(Exception error) { assertTrue(error.getMessage(),error.getMessage().contains(part)); return; } fail("Expected a refusal about "+part);
    }
    private static CustomKeyboardLayout template(int index) { return CustomKeyboardLayout.templates().get(index); }
    private static byte[] bytes(String text) { return text.getBytes(StandardCharsets.UTF_8); }

    @Test public void templatesAreCompleteAndSurviveAFile() {
        for(CustomKeyboardLayout layout:CustomKeyboardLayout.templates()) {
            String file=layout.export(); CustomKeyboardLayout read=CustomKeyboardLayout.imported(bytes(file));
            assertNotEquals("An import never replaces a saved layout",layout.id,read.id); read.id=layout.id; assertEquals(file,read.export());
            assertTrue(layout.safeDraft());
        }
        // The iPhone writes the same names and keeps whole numbers whole.
        assertTrue(template(0).export().contains("\"keyHeight\" : 46")); assertTrue(template(0).export().contains("\"width\" : 2.8"));
    }
    @Test public void aFileWrittenByTheIPhoneIsRead() {
        String key="{\"action\":\"character\",\"id\":\"%s\",\"text\":\"%s\",\"width\":1}",function="{\"action\":\"%s\",\"id\":\"%s\",\"text\":\"\",\"width\":1.25}"; StringBuilder letters=new StringBuilder(),functions=new StringBuilder();
        for(String row:new String[]{"qwertyuiop","asdfghjkl","zxcvbnm，"}) { letters.append('['); for(char c:row.toCharArray()) letters.append(String.format(key,"k"+(int)c,c)).append(','); letters.setCharAt(letters.length()-1,']'); letters.append(','); }
        for(String name:new String[]{"numbers","language","space","backspace","enter","buffer"}) functions.append(String.format(function,name,name)).append(',');
        CustomKeyboardLayout layout=CustomKeyboardLayout.imported(bytes("{\"formatVersion\":1,\"id\":\"A\",\"metrics\":{\"gap\":4,\"keyHeight\":50.5,\"padding\":3,\"split\":true,\"splitGap\":20,\"stagger\":false},\"name\":\"我的\\/布局\",\"rows\":["+letters+"["+functions.substring(0,functions.length()-1)+"]]}"));
        assertEquals("我的/布局",layout.name); assertEquals(4,layout.rows.size()); assertEquals(50.5,layout.keyHeight,0); assertTrue(layout.split); assertEquals("，",layout.rows.get(2).get(7).text);
    }
    @Test public void brokenLayoutsAreRefusedWithAReason() {
        refused("缺少字母键：q",() -> { CustomKeyboardLayout l=template(0); l.rows.get(0).get(0).text="1"; l.validated(); });
        refused("不能重复：w",() -> { CustomKeyboardLayout l=template(0); l.rows.get(0).get(0).text="w"; l.rows.get(0).add(new CustomKeyboardLayout.Key("x",CustomKeyboardLayout.Action.CHARACTER,"q",1)); l.validated(); });
        refused("空白槽位",() -> { CustomKeyboardLayout l=template(0); l.rows.get(0).get(0).text=""; assertTrue(l.safeDraft()); l.validated(); });
        refused("必要功能键",() -> { CustomKeyboardLayout l=template(0); l.rows.get(3).remove(4); l.validated(); });
        refused("过窄",() -> { CustomKeyboardLayout l=template(0); for(int i=0;i<6;i++) l.rows.get(0).add(new CustomKeyboardLayout.Key("n"+i,CustomKeyboardLayout.Action.CHARACTER,String.valueOf(i),4)); l.validated(); });
        refused("不支持的字段：color",() -> CustomKeyboardLayout.imported(bytes(template(0).export().replace("\"formatVersion\"","\"color\" : 1, \"formatVersion\""))));
        refused("格式版本",() -> CustomKeyboardLayout.imported(bytes(template(0).export().replace("\"formatVersion\" : 1","\"formatVersion\" : 2"))));
        refused("不是键位布局",() -> CustomKeyboardLayout.imported(bytes("{\"schema\":1}")));
        refused("JSON 格式",() -> CustomKeyboardLayout.imported(bytes("{\"a\":1,\"a\":2}"))); refused("JSON 格式",() -> Json.parse(new String(new char[2000]).replace("\0","[")));
        refused("256 KB",() -> CustomKeyboardLayout.imported(new byte[CustomKeyboardLayout.MAX_FILE+1]));
    }
    @Test public void keysStayInsideAndTouchCellsNeverOverlap() {
        for(CustomKeyboardLayout layout:CustomKeyboardLayout.templates()) for(boolean landscape:new boolean[]{false,true}) for(float width:new float[]{310,360,412,800}) {
            List<KeyboardLayout.Key> keys=layout.keyboard(width,landscape); assertEquals(33,keys.size()); float height=layout.height(landscape);
            for(int i=0;i<keys.size();i++) {
                KeyboardLayout.Key a=keys.get(i);
                assertTrue(a.x>=0 && a.y>=0 && a.x+a.width<=width+0.01f && a.y+a.height<=height+0.01f);
                assertTrue(a.visualX>=a.x-0.01f && a.visualX+a.visualWidth<=a.x+a.width+0.01f && a.visualY>=a.y-0.01f && a.visualY+a.visualHeight<=a.y+a.height+0.01f);
                for(int j=i+1;j<keys.size();j++) { KeyboardLayout.Key b=keys.get(j); assertFalse(a.x+a.width>b.x+0.01f && b.x+b.width>a.x+0.01f && a.y+a.height>b.y+0.01f && b.y+b.height>a.y+0.01f); }
            }
        }
        CustomKeyboardLayout layout=template(0); List<CustomKeyboardLayout.Frame> frames=layout.geometry(394,false);
        assertEquals(32.8f,frames.get(0).width,0.01f); assertEquals(6,frames.get(0).x,0.01f); assertEquals(25.4f,frames.get(10).x,0.01f); assertEquals(58,frames.get(10).y,0.01f); assertEquals(214,layout.height(false),0.01f);
    }
    private static String hamster() {
        StringBuilder yaml=new StringBuilder("keyboards:\n  - name: 测试 26 键\n    buttonInsets: 2\n    rows:\n");
        for(String row:new String[]{"qwertyuiop","asdfghjkl","zxcvbnm"}) { yaml.append("      - keys:\n"); for(char c:row.toCharArray()) yaml.append("          - action: {character: {char: ").append(c=='y' || c=='n'?"'"+c+"'":String.valueOf(c)).append("}}\n            width: {percentage: 0.1}\n            swipe: [{direction: up}]\n"); }
        return yaml+"      - keys:\n          - {action: {keyboardType: numeric}, width: {percentage: 0.2}}\n          - {action: space, width: available}\n          - {action: backspace, width: {percentage: 0.2}}\n          - {action: enter, width: {percentage: 0.2}}\n  - name: 九宫格\n    rows:\n      - keys:\n          - {action: space}\n";
    }
    @Test public void hamsterKeyboardsBecomeDrafts() throws Exception {
        File yaml=File.createTempFile("layout",".yaml"),zip=File.createTempFile("layout",".zip");
        try {
            Files.write(yaml.toPath(),bytes(hamster())); LayoutImport read=LayoutImport.inspect(yaml,"hamster.yaml");
            assertEquals(1,read.layouts.size()); CustomKeyboardLayout layout=read.layouts.get(0); assertEquals("测试 26 键",layout.name); assertEquals(4,layout.gap,0); assertTrue(layout.safeDraft()); assertEquals("y",layout.rows.get(0).get(5).text);
            assertTrue(read.notes.toString(),read.notes.toString().contains("滑动") && read.notes.toString().contains("九宫格") && read.notes.toString().contains("中 / 英"));
            layout.rows.get(3).add(new CustomKeyboardLayout.Key("lang",CustomKeyboardLayout.Action.LANGUAGE,"",1)); layout.validated();
            try(ZipOutputStream out=new ZipOutputStream(Files.newOutputStream(zip.toPath()))) { for(String name:new String[]{"Rime/hamster.custom.yaml","Rime/x.lua"}) { out.putNextEntry(new ZipEntry(name)); out.write(bytes(name.endsWith("lua")?"os.exit()":"patch:\n"+hamster().replaceAll("(?m)^","  "))); out.closeEntry(); } }
            assertEquals(1,LayoutImport.inspect(zip,"方案.ZIP").layouts.size());
            Files.write(yaml.toPath(),bytes("keyboards: [&a [*a]]")); refused("",() -> LayoutImport.inspect(yaml,"a.yml"));
            refused("请选择",() -> LayoutImport.inspect(yaml,"a.txt"));
        } finally { yaml.delete(); zip.delete(); }
    }
}
