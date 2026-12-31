package org.scholay.rimes.android;

import android.content.Context;
import android.content.SharedPreferences;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;

/** Validated keyboard preferences. Schema/layout writes always use one atomic editor update. */
public final class KeyboardSettings {
    public static final String PREFERENCES_NAME="keyboard";
    public static final String KEY_SCHEMA="schema";
    public static final String KEY_KEY_STYLE="key_style_v1";
    private static final String KEY_LAYOUT_REVISION="layout_schema_v120";
    public static final String KEY_LAYOUT="layout";
    public static final String KEY_THEME="theme";
    public static final String KEY_TRANSLATION_DIRECTION="translation_direction";
    public static final String KEY_LEARNING="learning";
    public static final String KEY_SYMBOL_GESTURE="symbol_gesture";
    public static final String KEY_NUMERIC_GRID="numeric_grid";
    public static final String KEY_WIDE_SPACE="wide_space";
    public static final String KEY_PORTRAIT_HEIGHT="portrait_height";
    public static final String KEY_LANDSCAPE_HEIGHT="landscape_height";
    /** Revision of the own layout in use; absent while a standard layout is chosen. */
    public static final String KEY_CUSTOM_LAYOUT="custom_layout_v1";
    /** Pets that take turns when the pet is tapped, separated by spaces; absent means all. */
    public static final String KEY_PET_ROTATION="pet_rotation_v1";
    /** Id of the own chord map in use, a space and its revision; absent for the built-in map. */
    public static final String KEY_CHORD_PROFILE="chord_profile_v1";
    public static final String KEY_ASSOCIATIONS="associations";
    public static final String KEY_ASSOCIATION_RESET="association_reset";
    public static final String KEY_INPUT_HABITS="input_habits_v1";
    public static final String KEY_AI_MOCK_ENABLED="ai_mock_enabled";
    public static final String KEY_BUFFER_TOOL="buffer_tool_v1";
    public static final String KEY_BUFFER_TOOLS_OPEN="buffer_tools_open_v1";
    public static final String DEFAULT_SCHEMA="rimes_pinyin";
    public static final String DEFAULT_LAYOUT="qwerty";
    public static final String DEFAULT_THEME="apple";
    public static final String DEFAULT_TRANSLATION_DIRECTION="auto";
    public static final boolean DEFAULT_LEARNING=true;
    public static final boolean DEFAULT_AI_MOCK_ENABLED=true;

    private static final List<String> SCHEMA_VALUES=values("rimes_pinyin","rimes_ziranma","rimes_wubi","lingxi_wubi","isaac2026");
    private static final List<String> LAYOUT_VALUES=values("qwerty","nineKey","orthogonal","splitOrthogonal");
    private static final List<String> DIRECTION_VALUES=values("auto","zh-en","en-zh");
    private static final List<String> THEME_VALUES=themeIDs();
    private final SharedPreferences preferences;

    public KeyboardSettings(Context context) {
        this(preferences(context));
    }
    public KeyboardSettings(SharedPreferences preferences) {
        if(preferences==null) throw new IllegalArgumentException("Keyboard preferences are required");
        this.preferences=preferences;
        if(!preferences.contains(KEY_LAYOUT_REVISION)) {
            Map<String,?> old=preferences.getAll();
            SharedPreferences.Editor migration=preferences.edit().putBoolean(KEY_LAYOUT_REVISION,true);
            if(old.get(KEY_LAYOUT) instanceof String && chord((String)old.get(KEY_LAYOUT))) migration.putString(KEY_SCHEMA,"isaac2026");
            migration.apply();
        }
    }
    private static SharedPreferences preferences(Context context) {
        if(context==null) throw new IllegalArgumentException("Keyboard context is required");
        return context.getSharedPreferences(PREFERENCES_NAME,Context.MODE_PRIVATE);
    }
    private static List<String> values(String... values) {
        return Collections.unmodifiableList(Arrays.asList(values));
    }
    private static List<String> themeIDs() {
        List<String> values=new ArrayList<>(KeyboardTheme.ALL.length);
        for(KeyboardTheme theme:KeyboardTheme.ALL) values.add(theme.id);
        return Collections.unmodifiableList(values);
    }
    public static List<String> schemaValues() { return SCHEMA_VALUES; }
    public static List<String> layoutValues() { return LAYOUT_VALUES; }
    public static List<String> themeValues() { return THEME_VALUES; }
    public static List<String> translationDirectionValues() { return DIRECTION_VALUES; }
    private static String normalized(String value,List<String> values,String fallback) {
        return values.contains(value)?value:fallback;
    }
    private static String text(Map<String,?> stored,String key,List<String> values,String fallback) {
        Object value=stored.get(key);
        return normalized(value instanceof String?(String)value:null,values,fallback);
    }
    private static boolean flag(Map<String,?> stored,String key,boolean fallback) {
        Object value=stored.get(key);
        return value instanceof Boolean?(Boolean)value:fallback;
    }
    private static boolean chord(String layout) {
        return "orthogonal".equals(layout) || "splitOrthogonal".equals(layout);
    }

    /** One getAll snapshot avoids mixing separate schema/layout change notifications. No read writes. */
    public Snapshot snapshot() {
        Map<String,?> stored=preferences.getAll();
        String schema=text(stored,KEY_SCHEMA,SCHEMA_VALUES,DEFAULT_SCHEMA);
        String layout=text(stored,KEY_LAYOUT,LAYOUT_VALUES,DEFAULT_LAYOUT);
        // Repair a legacy/inconsistent pair in the projection, preserving a valid selected schema.
        if("nineKey".equals(layout) && !DEFAULT_SCHEMA.equals(schema)) layout=DEFAULT_LAYOUT;
        return new Snapshot(schema,layout,text(stored,KEY_THEME,THEME_VALUES,DEFAULT_THEME),
                text(stored,KEY_TRANSLATION_DIRECTION,DIRECTION_VALUES,DEFAULT_TRANSLATION_DIRECTION),
                flag(stored,KEY_LEARNING,DEFAULT_LEARNING),BuildConfig.DEBUG && flag(stored,KEY_AI_MOCK_ENABLED,DEFAULT_AI_MOCK_ENABLED));
    }
    public String getSchema() { return snapshot().schema; }
    public String getLayout() { return snapshot().layout; }
    public String builtInRuntimeSchema(boolean chordEnabled) {
        Snapshot saved=snapshot();
        if("isaac2026".equals(saved.schema)) return "rimes_ziranma";
        return "nineKey".equals(saved.layout)?"rimes_pinyin9":saved.schema;
    }
    public String keyStyle() { Object value=preferences.getAll().get(KEY_KEY_STYLE); return value instanceof String && values("auto","flat","legacy").contains(value)?(String)value:"flat"; }
    public void setKeyStyle(String value) { preferences.edit().putString(KEY_KEY_STYLE,normalized(value,values("auto","flat","legacy"),"flat")).apply(); }
    /** The tool the Buffer was last used with; null is the plain Buffer. Only its name is kept. */
    public String bufferTool() { Object value=preferences.getAll().get(KEY_BUFFER_TOOL); return value instanceof String && !((String)value).isEmpty() && ((String)value).length()<=128?(String)value:null; }
    /** Whether the column of the Buffer's tools stands beside the keys. It starts folded away, and only the user changes it. */
    public boolean bufferToolsOpen() { return Boolean.TRUE.equals(preferences.getAll().get(KEY_BUFFER_TOOLS_OPEN)); }
    public void setBufferToolsOpen(boolean open) { if(open!=bufferToolsOpen()) preferences.edit().putBoolean(KEY_BUFFER_TOOLS_OPEN,open).apply(); }
    public void setBufferTool(String id) {
        if(java.util.Objects.equals(id,bufferTool())) return;
        if(id==null) preferences.edit().remove(KEY_BUFFER_TOOL).apply(); else preferences.edit().putString(KEY_BUFFER_TOOL,id).apply();
    }
    public String getTheme() { return snapshot().theme; }
    public String getTranslationDirection() { return snapshot().translationDirection; }
    public boolean isLearningEnabled() { return snapshot().learning; }
    public boolean isAiMockEnabled() { return snapshot().aiMockEnabled; }

    /** Layout and schema are independent. Only isaac2026 requests chord resolution. */
    public void setSchema(String value) {
        String schema=normalized(value,SCHEMA_VALUES,DEFAULT_SCHEMA);
        synchronized(preferences) {
            String layout=snapshot().layout;
            if("isaac2026".equals(schema)) layout="orthogonal";
            else if("nineKey".equals(layout) && !DEFAULT_SCHEMA.equals(schema)) layout=DEFAULT_LAYOUT;
            SharedPreferences.Editor edit=preferences.edit().putString(KEY_SCHEMA,schema).putString(KEY_LAYOUT,layout);
            if(!DEFAULT_LAYOUT.equals(layout)) edit.remove(KEY_CUSTOM_LAYOUT); edit.apply();
        }
    }
    /** Nine-key selects Pinyin. Chord layout retains the ordinary schema for later restoration. */
    public void setLayout(String value) {
        String layout=normalized(value,LAYOUT_VALUES,DEFAULT_LAYOUT);
        synchronized(preferences) {
            String schema="nineKey".equals(layout)?DEFAULT_SCHEMA:snapshot().schema;
            preferences.edit().putString(KEY_SCHEMA,schema).putString(KEY_LAYOUT,layout).remove(KEY_CUSTOM_LAYOUT).apply();
        }
    }
    /** An own layout replaces the letter page of the 26-key keyboard and nothing else. */
    void useCustomLayout(String revision) { preferences.edit().putString(KEY_LAYOUT,"qwerty").putString(KEY_CUSTOM_LAYOUT,revision).apply(); }
    String customLayoutRevision() { Object value=preferences.getAll().get(KEY_CUSTOM_LAYOUT); return value instanceof String && "qwerty".equals(getLayout())?(String)value:null; }
    java.util.Set<String> petRotation() {
        Object value=preferences.getAll().get(KEY_PET_ROTATION); java.util.LinkedHashSet<String> chosen=new java.util.LinkedHashSet<>();
        for(KeyboardTheme theme:KeyboardTheme.ALL) if(!(value instanceof String) || java.util.Arrays.asList(((String)value).split(" ")).contains(theme.id)) chosen.add(theme.id);
        if(chosen.isEmpty()) for(KeyboardTheme theme:KeyboardTheme.ALL) chosen.add(theme.id); return chosen;
    }
    /** At least one pet stays in the rotation; returns whether the change was kept. */
    boolean rotatePet(String id,boolean on) {
        java.util.Set<String> chosen=petRotation(); if(on) chosen.add(id); else chosen.remove(id); if(chosen.isEmpty()) return false;
        preferences.edit().putString(KEY_PET_ROTATION,String.join(" ",chosen)).apply(); return true;
    }
    void useChordProfile(String id) {
        SharedPreferences.Editor edit=preferences.edit(); if(id==null) edit.remove(KEY_CHORD_PROFILE); else edit.putString(KEY_CHORD_PROFILE,id+" "+java.util.UUID.randomUUID()); edit.apply();
    }
    String chordRevision() { Object value=preferences.getAll().get(KEY_CHORD_PROFILE); return value instanceof String?(String)value:null; }
    String chordProfile() { String value=chordRevision(); return value==null?null:value.split(" ")[0]; }
    public void setTheme(String value) {
        preferences.edit().putString(KEY_THEME,normalized(value,THEME_VALUES,DEFAULT_THEME)).apply();
    }
    public void setTranslationDirection(String value) {
        preferences.edit().putString(KEY_TRANSLATION_DIRECTION,normalized(value,DIRECTION_VALUES,DEFAULT_TRANSLATION_DIRECTION)).apply();
    }
    public void setLearningEnabled(boolean enabled) { preferences.edit().putBoolean(KEY_LEARNING,enabled).apply(); }
    public void setAiMockEnabled(boolean enabled) { preferences.edit().putBoolean(KEY_AI_MOCK_ENABLED,enabled).apply(); }

    // Android has always enabled hold/up; existing profiles retain that behavior.
    public String symbolGesture() { return text(preferences.getAll(),KEY_SYMBOL_GESTURE,values("off","hold","swipe"),"hold"); }
    public void setSymbolGesture(String mode) { preferences.edit().putString(KEY_SYMBOL_GESTURE,normalized(mode,values("off","hold","swipe"),"hold")).apply(); }
    public boolean numericGrid() { return flag(preferences.getAll(),KEY_NUMERIC_GRID,false); }
    public boolean wideSpace() { return flag(preferences.getAll(),KEY_WIDE_SPACE,true); }
    /** Words offered after a committed word. */
    public boolean associations() { return flag(preferences.getAll(),KEY_ASSOCIATIONS,true); }
    public void setAssociations(boolean value) { preferences.edit().putBoolean(KEY_ASSOCIATIONS,value).apply(); }
    String associationRevision() { Object value=preferences.getAll().get(KEY_ASSOCIATION_RESET); return value instanceof String?(String)value:""; }
    void resetAssociations() { preferences.edit().putString(KEY_ASSOCIATION_RESET,java.util.UUID.randomUUID().toString()).apply(); }
    public void setNumericGrid(boolean value) { preferences.edit().putBoolean(KEY_NUMERIC_GRID,value).apply(); }
    public void setWideSpace(boolean value) { preferences.edit().putBoolean(KEY_WIDE_SPACE,value).apply(); }
    public int heightPercent(boolean landscape) {
        Object value=preferences.getAll().get(landscape?KEY_LANDSCAPE_HEIGHT:KEY_PORTRAIT_HEIGHT);
        return value instanceof Integer?Math.min(130,Math.max(100,(Integer)value)):100;
    }
    public void setHeightPercent(boolean landscape,int value) { preferences.edit().putInt(landscape?KEY_LANDSCAPE_HEIGHT:KEY_PORTRAIT_HEIGHT,Math.min(130,Math.max(100,value))).apply(); }

    public org.json.JSONObject inputOptions(String scope) {
        try {
            String raw=preferences.getString(KEY_INPUT_HABITS,"{}");
            if(raw.length()>262144) return new org.json.JSONObject();
            org.json.JSONObject values=new org.json.JSONObject(raw).optJSONObject(scope);
            return values==null?new org.json.JSONObject():values;
        } catch(Exception e) { return new org.json.JSONObject(); }
    }
    public void setInputOption(String scope,String option,Boolean value) throws org.json.JSONException {
        synchronized(preferences) {
            org.json.JSONObject all=new org.json.JSONObject(preferences.getString(KEY_INPUT_HABITS,"{}"));
            org.json.JSONObject values=all.optJSONObject(scope);
            if(values==null) values=new org.json.JSONObject();
            if(value==null) values.remove(option); else values.put(option,value);
            all.put(scope,values);
            if(all.toString().length()>262144) throw new org.json.JSONException("Input preferences are too large");
            preferences.edit().putString(KEY_INPUT_HABITS,all.toString()).apply();
        }
    }

    public static final class Snapshot {
        public final String schema,layout,theme,translationDirection;
        public final boolean learning,aiMockEnabled;
        private Snapshot(String schema,String layout,String theme,String direction,boolean learning,boolean aiMockEnabled) {
            this.schema=schema; this.layout=layout; this.theme=theme; this.translationDirection=direction;
            this.learning=learning; this.aiMockEnabled=aiMockEnabled;
        }
    }
}
