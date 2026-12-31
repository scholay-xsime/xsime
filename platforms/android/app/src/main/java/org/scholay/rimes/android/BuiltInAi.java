package org.scholay.rimes.android;

import android.content.Context;
import android.content.SharedPreferences;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * What the keyboard has to know of 犀术AI before anybody uses it: whether there is one, and which AI
 * service the user wants. The app writes it down when the account changes, so that the keyboard
 * neither loads the account nor asks a server to draw itself. No name, address or token is here.
 */
final class BuiltInAi {
    static final String KEY="built_in_ai_v1";
    /** Where questions go, for the keyboard's own line about it. */
    static final String SITE="https://xsime.com";
    static final class Note {
        final boolean signedIn,offered;
        /** The filed model behind it, ready to show. */
        final String model;
        /** Null until the user has chosen between 犀术AI and a service of their own. */
        final Boolean chosen;
        Note(boolean signedIn,boolean offered,String model,Boolean chosen) { this.signedIn=signedIn; this.offered=offered; this.model=model; this.chosen=chosen; }
        /** A service that was set up before stays the one in use until the user says otherwise. */
        boolean inUse(boolean hasOwn) { return offered && (chosen==null?!hasOwn:chosen); }
    }
    private static final Object LOCK=new Object();
    private final SharedPreferences preferences;
    BuiltInAi(Context context) { this(context.getSharedPreferences(KeyboardSettings.PREFERENCES_NAME,Context.MODE_PRIVATE)); }
    BuiltInAi(SharedPreferences preferences) { this.preferences=preferences; }

    Note note() {
        try {
            JSONObject json=new JSONObject(preferences.getString(KEY,"{}"));
            boolean signedIn=json.optBoolean("signedIn");
            return new Note(signedIn,signedIn && json.optBoolean("offered"),json.optString("model"),json.has("chosen")?json.optBoolean("chosen"):null);
        } catch(JSONException | ClassCastException damaged) { return new Note(false,false,"",null); }
    }
    /** Null leaves the choice to {@link Note#inUse}. */
    void choose(Boolean builtIn) { synchronized(LOCK) { Note old=note(); write(old,new Note(old.signedIn,old.offered,old.model,builtIn)); } }
    /** Takes over what is known of the account now. What is not known stays as it was. */
    void follow(UserAccount.State account) {
        if(!account.loaded) return;
        synchronized(LOCK) {
            Note old=note();
            if(!account.signedIn()) write(old,new Note(false,false,"",null));
            else if(!account.aiKnown) write(old,new Note(true,old.offered,old.model,old.chosen));
            else write(old,new Note(true,account.aiOffered,account.model,account.aiOffered?old.chosen:null));
        }
    }
    private void write(Note old,Note next) {
        if(old.signedIn==next.signedIn && old.offered==next.offered && old.model.equals(next.model) && java.util.Objects.equals(old.chosen,next.chosen)) return;
        try {
            JSONObject json=new JSONObject().put("signedIn",next.signedIn).put("offered",next.offered).put("model",next.model);
            if(next.chosen!=null) json.put("chosen",next.chosen.booleanValue());
            preferences.edit().putString(KEY,json.toString()).apply();
        } catch(JSONException impossible) { throw new IllegalStateException(impossible); }
    }
}
