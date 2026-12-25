package org.scholay.rimes.core;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Number and symbol pages plus the nine-key punctuation strip. iOS keeps the same table in
 * PunctuationLayout.swift; both are checked against Shared's punctuation-layout.tsv fixture.
 */
public final class PunctuationLayout {
    private static final String[] NUMERIC={"1234567890","-/:;()$&@\"",".,?!'"};
    private static final String[] SYMBOLS={"[]{}#%^*+=","_\\|~<>€£¥•",".,?!'"};
    /** Chinese input shows the marks it types. The half-width '.' stays for decimals. */
    private static final String[] CHINESE_NUMERIC={"1234567890","-/：；（）￥@“”","。，、？！."};
    private static final String[] CHINESE_SYMBOLS={"【】｛｝#%^*+=","_—\\｜～《》$&·","…‘’「」〈〉"};
    /** Full-width marks that settle the composition before they are typed. */
    public static final List<String> STRIP=Collections.unmodifiableList(
            Arrays.asList("，","。","？","！","、","：","；","…","“","”","（","）"));
    /** The nine-key list left of the letters, as in the iPhone's NineKeyPunctuationList. */
    public static final List<String> NINE_MARKS=Collections.unmodifiableList(
            Arrays.asList("，","。","？","！","…","、","：","；","“","”","（","）","《","》","～","·"));
    /** Opened in the candidate row by the nine-key 1 @# key. */
    public static final List<String> NINE_SYMBOLS=Collections.unmodifiableList(
            Arrays.asList("@","#",".","/","-","_",":","~","*","&","%","+","=","$"));
    private static final String SENTENCE_MARKS="，。？！、：；";
    private PunctuationLayout() {}
    public static String[] rows(boolean symbols,boolean chinese) {
        return (symbols?(chinese?CHINESE_SYMBOLS:SYMBOLS):(chinese?CHINESE_NUMERIC:NUMERIC)).clone();
    }
    /** A sentence mark typed first on a number page was the reason for opening it. */
    public static boolean returnsToLetters(String text) {
        return text.length()==1 && SENTENCE_MARKS.contains(text);
    }
}
