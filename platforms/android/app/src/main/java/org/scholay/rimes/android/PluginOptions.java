package org.scholay.rimes.android;

import android.content.Context;
import android.content.SharedPreferences;
import org.scholay.rimes.core.Poem;
import org.scholay.rimes.core.TextArt;

/** What a person chose for the poem and picture plug-ins. The app writes the library, the keyboard the choices. */
final class PluginOptions {
    static final String KEY_LIBRARY="poem_library_v1",KEY_POEM="poem_options_v1",KEY_ART="text_art_v1";
    private final SharedPreferences preferences;
    PluginOptions(Context context) { preferences=context.getSharedPreferences(KeyboardSettings.PREFERENCES_NAME,Context.MODE_PRIVATE); }
    private String text(String key) { Object value=preferences.getAll().get(key); return value instanceof String?(String)value:null; }
    Poem.Library library() { return Poem.Library.decode(text(KEY_LIBRARY)); }
    void library(Poem.Library value) { preferences.edit().putString(KEY_LIBRARY,value.encode()).apply(); }
    Poem.Options poem() { return Poem.Options.decode(text(KEY_POEM)); }
    void poem(Poem.Options value) { preferences.edit().putString(KEY_POEM,value.encode()).apply(); }
    TextArt art() { String[] value=String.valueOf(text(KEY_ART)).split(" "); try { return new TextArt(!value[0].equals("hanzi"),Integer.parseInt(value[1])); } catch(RuntimeException unset) { return new TextArt(true,10); } }
    void art(TextArt value) { preferences.edit().putString(KEY_ART,(value.blocks?"blocks ":"hanzi ")+value.size).apply(); }
    /** Extra rules for this request, or null for plug-ins without choices. Refuses with a sentence for the person. */
    String rules(String plugin,String source) { return plugin.equals("poem")?Poem.instruction(source,poem(),library()):plugin.equals("art")?art().instruction():null; }
}
