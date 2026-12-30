package org.scholay.rimes.android;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;

/** This phone among the user's devices, as the service core last described it. Never changes; a new one takes its place. */
final class DeviceState {
    static final class Device {
        final String id,name,platformName,status,statusText,removal; final boolean computer;
        /** Milliseconds; 0 when it is not known. */
        final long pairedAt,lastSeen;
        private Device(JSONObject json) {
            id=json.optString("id"); name=json.optString("name"); platformName=json.optString("platformName"); status=json.optString("status"); statusText=json.optString("statusText"); removal=json.optString("removal");
            computer=json.optBoolean("isComputer"); pairedAt=millis(json,"pairedAt"); lastSeen=millis(json,"lastSeen");
        }
    }
    static final class Transfer {
        final String device,state,text; final long createdAt;
        Transfer(JSONObject json) { device=json.optString("device"); state=json.optString("state"); text=json.optString("stateText"); createdAt=millis(json,"createdAt"); }
        /** It has left, or is at the other device. */
        boolean isSent() { return state.equals("sent") || state.equals("delivered"); }
        /** It is kept here and goes out by itself. */
        boolean isWaiting() { return state.equals("waiting"); }
    }

    final boolean loaded,signedIn,canSend,canSync,needsReset;
    final String name,problem,pairing,pairedName,pairingFailure,sync,syncText;
    final long syncedAt;
    final List<Device> devices,unpaired,computers;
    final List<Transfer> transfers;
    /** How many devices a text can go to. */
    final int recipients;
    private final String source;

    DeviceState(JSONObject json) {
        loaded=json.optBoolean("loaded"); signedIn=json.optBoolean("signedIn"); canSend=json.optBoolean("canSend"); canSync=json.optBoolean("canSync");
        name=json.optString("name"); problem=text(json,"problem");
        JSONObject pair=object(json,"pairing"); pairing=pair.optString("state","idle"); pairedName=pair.optString("name"); pairingFailure=text(pair,"failure");
        JSONObject settings=object(json,"sync"); sync=settings.optString("state","off"); syncText=settings.optString("text"); syncedAt=millis(settings,"at"); needsReset=settings.optBoolean("needsReset");
        devices=devices(json.optJSONArray("devices")); unpaired=devices(json.optJSONArray("unpaired"));
        List<String> reachable=new ArrayList<>(); JSONArray ids=json.optJSONArray("recipients"); for(int i=0;ids!=null && i<ids.length();i++) reachable.add(ids.optString(i)); recipients=reachable.size();
        List<Device> targets=new ArrayList<>(); for(Device device:devices) if(device.computer && reachable.contains(device.id)) targets.add(device); computers=Collections.unmodifiableList(targets);
        List<Transfer> sent=new ArrayList<>(); JSONArray rows=json.optJSONArray("transfers"); for(int i=0;rows!=null && i<rows.length();i++) if(rows.optJSONObject(i)!=null) sent.add(new Transfer(rows.optJSONObject(i))); transfers=Collections.unmodifiableList(sent);
        // The revision counts looks as well as changes.
        JSONObject compared=copy(json); compared.remove("revision"); source=compared.toString();
    }
    /** Whether a text is kept here until there is a connection. */
    boolean waits() { for(Transfer transfer:transfers) if(transfer.isWaiting()) return signedIn; return false; }
    Device device(String id) { for(Device device:devices) if(device.id.equals(id)) return device; for(Device device:unpaired) if(device.id.equals(id)) return device; return null; }
    @Override public boolean equals(Object other) { return other instanceof DeviceState && ((DeviceState)other).source.equals(source); }
    @Override public int hashCode() { return source.hashCode(); }

    private static List<Device> devices(JSONArray rows) { List<Device> all=new ArrayList<>(); for(int i=0;rows!=null && i<rows.length();i++) if(rows.optJSONObject(i)!=null) all.add(new Device(rows.optJSONObject(i))); return Collections.unmodifiableList(all); }
    private static JSONObject copy(JSONObject json) { try { return new JSONObject(json.toString()); } catch(org.json.JSONException impossible) { throw new IllegalArgumentException(impossible); } }
    private static JSONObject object(JSONObject json,String name) { JSONObject value=json.optJSONObject(name); return value==null?new JSONObject():value; }
    private static String text(JSONObject json,String name) { return json.isNull(name)?null:json.optString(name); }
    /** The core counts in seconds. */
    private static long millis(JSONObject json,String name) { return json.isNull(name)?0:Math.round(json.optDouble(name,0)*1000); }
}
