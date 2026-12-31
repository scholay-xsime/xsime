package org.scholay.rimes.core;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.List;
import org.junit.Test;
import static org.junit.Assert.*;

public final class PoemTest {
    @Test public void acrosticsHideOnlyTheWrittenCharacters() {
        Poem.Options options=new Poem.Options(); options.mode="acrosticHead"; options.length=5; Poem.Library library=new Poem.Library();
        String text=Poem.instruction("春暖， 花 开！",options,library); assertTrue(text,text.contains("「春暖花开」这 4 个字作为每一句的第一个字，共 4 句") && text.contains("每句 5 个字") && text.contains("6. 只输出")==false && text.contains("4. 只输出诗的正文"));
        for(String[] bad:new String[][]{{"，。 ","先写下"},{"一二三四五六七八九十一二三四五六七","最多藏 16"}}) try { Poem.instruction(bad[0],options,library); fail(); } catch(IllegalArgumentException error) { assertTrue(error.getMessage().contains(bad[1])); }
    }
    @Test public void ownFormsAndChosenCardsReachThePrompt() {
        Poem.Library library=new Poem.Library(); library.patterns.add(new Poem.Pattern("P","晚安"," 每句以“你”结尾 ",6)); library.cards.add(new Poem.Card("A","春",Poem.Card.split("杏花 细雨，燕归、东风"))); library.cards.add(new Poem.Card("B","冬",Arrays.asList("雪")));
        library=Poem.Library.decode(library.encode()); Poem.Options options=new Poem.Options(); options.pattern="P"; options.length=0; options.cards.add("A"); options=Poem.Options.decode(options.encode());
        String text=Poem.instruction("夜",options,library); assertTrue(text,text.contains("全诗共 6 句") && text.contains("句式：每句以“你”结尾") && text.contains("：杏花、细雨、燕归、东风。") && !text.contains("雪") && !text.contains("个字（"));
        options.pattern="gone"; assertTrue(Poem.instruction("夜",options,library).contains("句式：绝句")); assertEquals("improvise",Poem.Options.decode("{\"mode\":\"x\",\"lineLength\":9}").mode); assertTrue(Poem.Library.decode("[broken").cards.isEmpty());
    }
    @Test public void everyPictureKeepsItsFrame() {
        TextArt blocks=new TextArt(true,4); List<String> rows=blocks.normalize("这是一只猫：\n```\n🟥🟥🟥🟥🟥\n🟦x🟦\n```"); assertEquals(Arrays.asList("⬜⬜⬜⬜","🟥🟥🟥🟥","🟦🟦⬜⬜","⬜⬜⬜⬜"),rows);
        List<String> words=new TextArt(false,4).normalize("好的：\n山 水\n"); assertEquals(4,words.size()); assertEquals("山\u3000水\u3000",words.get(1)); assertEquals("\u3000\u3000\u3000\u3000",words.get(3)); assertTrue(blocks.instruction().contains("4 格宽、4 行高"));
    }
    @Test public void theBundledPetsSplitIntoPictures() throws Exception {
        Path pets=Paths.get("../../ios/Resources/Pets"); if(!Files.isDirectory(pets)) pets=Paths.get("platforms/ios/Resources/Pets"); if(!Files.isDirectory(pets)) pets=Paths.get("../ios/Resources/Pets");
        int read=0; try(java.nio.file.DirectoryStream<Path> files=Files.newDirectoryStream(pets,"*.png")) {
            for(Path file:files) { Apng clip=Apng.read(Files.readAllBytes(file)); assertEquals(96,clip.width); assertTrue(clip.frames.size()>=7);
                for(Apng.Frame frame:clip.frames) { java.awt.image.BufferedImage image=javax.imageio.ImageIO.read(new java.io.ByteArrayInputStream(frame.png)); assertTrue(file+"",image!=null && frame.x+image.getWidth()<=96 && frame.y+image.getHeight()<=96 && frame.millis>=20); } read++; }
        }
        assertEquals(20,read);
    }
}
