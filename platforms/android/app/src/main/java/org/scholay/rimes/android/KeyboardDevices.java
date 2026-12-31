package org.scholay.rimes.android;

import android.content.Context;
import java.util.Collections;
import java.util.List;
import java.util.Objects;

/**
 * What the keyboard shows of the user's own devices: which computers the plane key can send to, and
 * how many texts have come. It only looks at what the account has in memory; nothing here waits.
 */
class KeyboardDevices {
    /** What the plane key does with the Buffer now. */
    static final class Sending {
        enum Kind {
            /** Nobody is signed in: the keyboard does not bring it up. */
            HIDDEN,
            /** Signed in, but nothing can be sent, for {@link #reason}. */
            BLOCKED,
            /** The plane key sends. There are no computers for the moment it takes to read them. */
            READY
        }
        final Kind kind; final List<DeviceState.Device> computers;
        /** The one a tap sends to. Null when the user has to say which. */
        final DeviceState.Device direct;
        /** The first for a key, the second for a message. */
        final String brief,reason;
        Sending(Kind kind,List<DeviceState.Device> computers,DeviceState.Device direct,String brief,String reason) { this.kind=kind; this.computers=computers; this.direct=direct; this.brief=brief; this.reason=reason; }
        private static Sending blocked(String brief,String reason) { return new Sending(Kind.BLOCKED,Collections.emptyList(),null,brief,reason); }
        private static Sending blocked(String reason) { return blocked(reason,reason); }
        boolean ready() { return kind==Kind.READY; }
        private boolean same(Sending other) {
            if(kind!=other.kind || !Objects.equals(reason,other.reason) || computers.size()!=other.computers.size() || (direct==null)!=(other.direct==null) || direct!=null && !direct.id.equals(other.direct.id)) return false;
            for(int i=0;i<computers.size();i++) if(!computers.get(i).id.equals(other.computers.get(i).id) || !computers.get(i).name.equals(other.computers.get(i).name)) return false; return true;
        }
    }
    static final String SIGN_IN_FIRST="登录后可以发送到自己的电脑。打开 犀术IME App，在“我的”里登录。",READING="正在读取设备…",PAIR_FIRST="还没有配对电脑。打开 犀术IME App，在“我的 → 我的设备”里扫码配对。";

    private final Context context; private final BuiltInAi note;
    private Sending known;
    KeyboardDevices(Context context) { this.context=context; note=new BuiltInAi(context); }
    UserAccount account() { return UserAccount.of(context); }
    void send(String text,String title,String computer,UserAccount.Sent sent) { account().send(text,title,computer,sent); }

    /** A text that went nowhere, and whose field was left before that was known. In memory only. */
    static final class Unsent {
        final String text;
        /** It is an answer of an AI, and is sent as one the next time too. */
        final boolean ai;
        Unsent(String text,boolean ai) { this.text=text; this.ai=ai; }
    }

    /** Whether somebody is signed in, from the keyboard's own note. */
    boolean signedIn() { return note.note().signedIn; }
    /** 信箱 is there with the account, and as long as it holds something. */
    boolean offersInbox() { return !account().inbox().items().isEmpty() || signedIn(); }
    /** The same object as long as nothing about it has changed. */
    Sending sending() { Sending now=look(); if(known==null || !known.same(now)) known=now; return known; }
    private Sending look() {
        if(!signedIn()) return new Sending(Sending.Kind.HIDDEN,Collections.emptyList(),null,"","");
        DeviceState state=account().devices();
        if(!state.loaded) return account().couldSend()?new Sending(Sending.Kind.READY,Collections.emptyList(),null,"",""):Sending.blocked(READING);
        if(!state.signedIn) return Sending.blocked("登录已失效，请重新登录。");
        if(!state.canSend) return Sending.blocked(account().words().optString("membersOnly"));
        if(state.computers.isEmpty()) return state.problem!=null?Sending.blocked(state.problem):Sending.blocked("先在 App 里配对电脑",PAIR_FIRST);
        return new Sending(Sending.Kind.READY,state.computers,state.computers.size()==1?state.computers.get(0):account().lastComputer(),"","");
    }
    /** What stands above the texts: that no more come in, or what is wrong. Null when nothing is. */
    String trouble() { return account().inbox().isFull()?"信箱满了。删掉一些才能继续收。":signedIn()?account().devices().problem:null; }
    String empty() {
        DeviceState state=account().devices(); if(state.loaded && state.signedIn && state.computers.isEmpty()) return PAIR_FIRST;
        return "还没有收到文字。在电脑的缓冲区里点“发送到手机”，文字就会出现在这里。";
    }
}
