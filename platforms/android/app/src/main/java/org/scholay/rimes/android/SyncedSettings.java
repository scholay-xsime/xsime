package org.scholay.rimes.android;

import android.content.SharedPreferences;
import java.util.Iterator;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * The settings that can be the same on all of the user's devices, in the names they share: the
 * five wubi habits of both schemes, and the languages of 翻译. Everything else stays on this phone.
 *
 * <p>What this phone does not have (reading translations aloud) is not named, so that it is never
 * applied here nor taken away from the others.
 */
final class SyncedSettings {
    private static final String[][] SCHEMES={{"wubi86","builtin:rimes_wubi"},{"lingxi_wubi","builtin:lingxi_wubi"}};
    private static final String[] OPTIONS={"rimes_wubi_manual_commit","rimes_wubi_fifth_code","full_shape","extended_charset","ascii_punct"};
    static final String LANGUAGES="translation/languages";
    /** What the core takes for "nobody has chosen". */
    static final String STANDARD_LANGUAGES="zh-Hans>en";
    private static final String BACK="en>zh-Hans";
    /** Two languages chosen on another device that this phone has no word for, and the direction here at that time. */
    static final String KEY_OTHER_LANGUAGES="translation_languages_v1";
    private final SharedPreferences preferences;
    SyncedSettings(SharedPreferences preferences) { this.preferences=preferences; }

    static boolean concerns(String key) { return KeyboardSettings.KEY_INPUT_HABITS.equals(key) || KeyboardSettings.KEY_TRANSLATION_DIRECTION.equals(key); }

    /** Every setting that syncs, null for one the user never chose. Throws rather than let a damaged one look like that. */
    JSONObject read() throws JSONException {
        synchronized(preferences) {
            JSONObject values=new JSONObject(),habits=habits();
            for(String[] scheme:SCHEMES) {
                JSONObject chosen=habits.optJSONObject(scheme[1]); if(chosen==null && habits.has(scheme[1])) throw new JSONException("Input preferences are damaged");
                for(String option:OPTIONS) values.put("habit/"+scheme[0]+"/"+option,chosen==null || !chosen.has(option)?JSONObject.NULL:chosen.getBoolean(option));
            }
            String languages=languages(); return values.put(LANGUAGES,languages==null?JSONObject.NULL:languages);
        }
    }
    /** Takes over all of them, or throws and changes nothing. */
    void apply(JSONObject changes) throws JSONException {
        synchronized(preferences) {
            JSONObject habits=habits(); SharedPreferences.Editor edit=preferences.edit(); boolean habitsChanged=false;
            for(Iterator<String> names=changes.keys();names.hasNext();) {
                String name=names.next(); boolean known=false;
                if(name.equals(LANGUAGES)) { languages(changes.isNull(name)?STANDARD_LANGUAGES:changes.getString(name),edit); continue; }
                for(String[] scheme:SCHEMES) for(String option:OPTIONS) if(name.equals("habit/"+scheme[0]+"/"+option)) {
                    JSONObject chosen=habits.optJSONObject(scheme[1]); if(chosen==null) habits.put(scheme[1],chosen=new JSONObject());
                    if(changes.isNull(name)) chosen.remove(option); else chosen.put(option,changes.getBoolean(name));
                    known=habitsChanged=true;
                }
                if(!known) throw new JSONException("Not a setting of this phone");
            }
            if(habitsChanged) edit.putString(KeyboardSettings.KEY_INPUT_HABITS,habits.toString());
            if(!edit.commit()) throw new JSONException("The settings could not be written");
        }
    }
    /** The user has chosen a direction here since: that is what counts from now on, also when it is chosen back. */
    void directionChosen() {
        synchronized(preferences) { Object other=preferences.getAll().get(KEY_OTHER_LANGUAGES); if(other!=null && !(other instanceof String && ((String)other).startsWith(direction()+" "))) preferences.edit().remove(KEY_OTHER_LANGUAGES).apply(); }
    }
    private JSONObject habits() throws JSONException {
        Object raw=preferences.getAll().get(KeyboardSettings.KEY_INPUT_HABITS); if(raw==null) return new JSONObject();
        if(!(raw instanceof String)) throw new JSONException("Input preferences are damaged"); return new JSONObject((String)raw);
    }
    private String direction() { return new KeyboardSettings(preferences).getTranslationDirection(); }
    private String languages() {
        String direction=direction(); Object other=preferences.getAll().get(KEY_OTHER_LANGUAGES);
        // Until the user chooses a direction here, the others keep the languages they agreed on.
        if(other instanceof String && ((String)other).startsWith(direction+" ")) return ((String)other).substring(direction.length()+1);
        return direction.equals("en-zh")?BACK:direction.equals("zh-en")?STANDARD_LANGUAGES:null;
    }
    private void languages(String pair,SharedPreferences.Editor edit) {
        String now=languages(); if(pair.equals(now) || pair.equals(STANDARD_LANGUAGES) && now==null) return;
        if(pair.equals(STANDARD_LANGUAGES)) { edit.remove(KEY_OTHER_LANGUAGES); if(direction().equals("en-zh")) edit.putString(KeyboardSettings.KEY_TRANSLATION_DIRECTION,KeyboardSettings.DEFAULT_TRANSLATION_DIRECTION); }
        else if(pair.equals(BACK)) edit.remove(KEY_OTHER_LANGUAGES).putString(KeyboardSettings.KEY_TRANSLATION_DIRECTION,"en-zh");
        else edit.putString(KEY_OTHER_LANGUAGES,direction()+" "+pair);
    }
}
