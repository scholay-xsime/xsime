package org.scholay.rimes.android;

import android.content.Intent;
import android.content.res.ColorStateList;
import android.net.Uri;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

/**
 * The account on the app's pages, as on the iPhone: a row on the card of 首页, the card in 我的, and
 * the pages 服务与账号 and 注销账号. Optional everywhere, and nothing here leads to a membership: it
 * is given by the service's owner.
 */
final class AccountPages implements UserAccount.Listener {
    static final String ACCOUNT="account",DELETE="account.delete";
    static final String PRIVACY=BuiltInAi.SITE+"/privacy/";
    private final SetupActivity page;
    private final UserAccount account;
    private final BuiltInAi builtIn;
    /** What the switch to help improve 犀术AI was just set to, until the service has answered. */
    private Boolean wanted;
    private boolean stillThere;
    // On the page 注销账号, which is not drawn anew while a password is typed.
    private TextView trouble,confirm; private EditText password; private View controls;
    private UserAccount.State drawn;
    /** The question for the server's address while it is open, and its field. */
    android.app.AlertDialog serverQuestion; EditText serverField;

    AccountPages(SetupActivity page) { this.page=page; account=UserAccount.of(page); builtIn=new BuiltInAi(page); }
    void start() {
        account.observe(this); account.arrive();
        // On 注销账号 the user may just have deleted the account in the browser. Asking now would find a
        // sign-in that is over, before "我已注销" can clear what is left here. That button asks.
        if(!page.shownPage().equals(DELETE) || !account.state().loaded) { account.come(); if(page.shownPage().equals(ACCOUNT)) account.show(); }
        if(!account.state().equals(drawn)) accountChanged();
    }
    void stop() { account.forget(this); account.rest(); }
    private static boolean shows(String name) { return name.equals(ACCOUNT) || name.equals(DELETE); }
    private String t(String chinese,String english) { return page.t(chinese,english); }
    private boolean large() { return page.getResources().getConfiguration().fontScale>1.3f; }

    @Override public void accountChanged() {
        String shown=page.shownPage();
        if(shown.equals(DELETE) && account.state().signedIn()) { progress(); return; }
        if(shown.equals(DELETE)) { page.leave(DELETE); return; }
        // The page AI 服务 holds what the user is typing. It shows a change the next time it opens.
        if(shows(shown) || shown.equals("home") || shown.equals("me") || shown.equals("hub")) page.redraw();
    }

    // 首页 and 我的

    /** Who is signed in, or the way to sign in. Until that is known the row only keeps its height. */
    void homeRow(LinearLayout card) {
        UserAccount.State state=drawn=account.state();
        View line=new View(page); line.setBackgroundColor(page.separator); LinearLayout.LayoutParams rule=new LinearLayout.LayoutParams(-1,Math.max(1,page.dp(0.5f))); rule.setMargins(page.dp(16),0,page.dp(16),0); card.addView(line,rule);
        LinearLayout row=new LinearLayout(page); row.setGravity(Gravity.CENTER_VERTICAL); row.setPadding(page.dp(16),page.dp(12),page.dp(16),page.dp(12)); row.setMinimumHeight(page.dp(56)); row.setTag("settings.home.account");
        View symbol=page.icon(KeyboardIcon.PERSON,page.accent,24); ((LinearLayout.LayoutParams)symbol.getLayoutParams()).setMarginEnd(page.dp(16)); row.addView(symbol);
        String name=!state.signedIn()?t("登录或注册","Sign in or register"):state.name.isEmpty()?t("已登录","Signed in"):state.name;
        LinearLayout labels=page.column(); labels.addView(name(name,17,false)); row.addView(labels,new LinearLayout.LayoutParams(0,-2,1));
        String standing=!state.signedIn()?null:state.member?t("会员","Member"):state.name.isEmpty()?null:t("已登录","Signed in");
        if(standing!=null) { TextView mark=state.member?badge():page.text(standing,13,page.secondary,false); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-2,-2); if(large()) { frame.topMargin=page.dp(4); labels.addView(mark,frame); } else { frame.setMargins(page.dp(8),0,page.dp(6),0); row.addView(mark,frame); } }
        row.addView(page.icon(KeyboardIcon.CHEVRON_RIGHT,page.secondary,16)); page.clickable(row,() -> page.navigate(ACCOUNT)); row.setContentDescription(name+(standing==null?"":", "+standing));
        if(unknown(state)) { row.setVisibility(View.INVISIBLE); line.setVisibility(View.INVISIBLE); }
        card.addView(row,new LinearLayout.LayoutParams(-1,-2));
    }
    /** The card at the top of 我的. */
    void card() {
        UserAccount.State state=drawn=account.state();
        LinearLayout card=page.group(); card.setBackground(page.shape((page.accent&0x00FFFFFF)|0x14000000,24));
        LinearLayout row=new LinearLayout(page); row.setGravity(Gravity.CENTER_VERTICAL); row.setPadding(page.dp(16),page.dp(16),page.dp(16),page.dp(16)); row.setTag("settings.me.account");
        View symbol=page.icon(KeyboardIcon.PERSON,page.accent,40); ((LinearLayout.LayoutParams)symbol.getLayoutParams()).setMarginEnd(page.dp(16)); row.addView(symbol);
        String title=!state.signedIn()?t("登录或注册","Sign in or register"):state.name.isEmpty()?t("已登录","Signed in"):state.name;
        String detail=!state.signedIn()?state.official?t("登录后直接使用犀术AI","Sign in to use XSIME AI"):t("服务与账号","Service & account"):state.member?state.membership:t("服务与账号","Service & account");
        LinearLayout labels=page.column(); labels.addView(name(title,17,true)); LinearLayout below=new LinearLayout(page); below.setGravity(Gravity.CENTER_VERTICAL); below.setPadding(0,page.dp(6),0,0);
        if(state.member) { LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-2,-2); frame.setMarginEnd(page.dp(8)); below.addView(badge(),frame); }
        below.addView(page.text(detail,13,page.secondary,false),new LinearLayout.LayoutParams(0,-2,1)); labels.addView(below); row.addView(labels,new LinearLayout.LayoutParams(0,-2,1));
        row.addView(page.icon(KeyboardIcon.CHEVRON_RIGHT,page.secondary,16)); page.clickable(row,() -> page.navigate(ACCOUNT)); row.setContentDescription(title+", "+(state.member?t("会员","Member")+", ":"")+detail);
        if(unknown(state)) labels.setVisibility(View.INVISIBLE);
        card.addView(row,new LinearLayout.LayoutParams(-1,-2));
    }
    private static boolean unknown(UserAccount.State state) { return !state.loaded && state.error==null && !state.signingIn(); }
    private TextView name(String value,float size,boolean bold) { TextView view=page.text(value,size,page.ink,bold); view.setMaxLines(large()?3:1); view.setEllipsize(TextUtils.TruncateAt.MIDDLE); if(!large()) view.setSingleLine(true); return view; }
    private TextView badge() {
        TextView view=page.text(t("会员","Member"),12,page.dark()?0xFF06201F:0xFFFFFFFF,true); view.setPadding(page.dp(8),page.dp(2),page.dp(8),page.dp(3)); view.setBackground(page.shape(page.accent,12)); view.setSingleLine(true); view.setTag("account.member"); return view;
    }

    /** The way to an AI service for someone who has none: signing in is the short one. */
    void aiEntry() {
        UserAccount.State state=account.state(); BuiltInAi.Note note=builtIn.note();
        if(new OpenAiSettings(page).snapshot().enabled) return;
        // 犀术AI is the official service's: a server of the user's own has none to sign in for.
        if(!state.official) { if(!unknown(state)) page.row(page.group(),KeyboardIcon.MAGIC_WAND,t("还没有 AI 服务","No AI service yet"),t("先添加一个，AI 功能才能使用","Add one to use the AI features"),null,"ai.entry.add",() -> page.navigate("ai")); return; }
        if(!note.signedIn && !unknown(state)) page.row(page.group(),KeyboardIcon.PERSON,t("登录后使用犀术AI","Sign in to use XSIME AI"),t("不用填 API Key","No API key needed"),null,"ai.entry.signIn",() -> page.navigate(ACCOUNT));
        else if(note.signedIn) page.row(page.group(),KeyboardIcon.MAGIC_WAND,t("还没有 AI 服务","No AI service yet"),t("先添加一个，AI 功能才能使用","Add one to use the AI features"),null,"ai.entry.add",() -> page.navigate("ai"));
    }
    /** On the page AI 服务: 犀术AI, and beside it the user's own when there is one. */
    void aiServices() {
        BuiltInAi.Note note=builtIn.note(); OpenAiSettings.Snapshot own=new OpenAiSettings(page).own();
        if(!account.state().official) return;
        if(!note.signedIn) { page.row(page.group(),KeyboardIcon.PERSON,t("犀术AI","XSIME AI"),t("登录后直接使用，不用填 API Key","Sign in to use it. No API key needed"),null,"ai.entry.signIn",() -> page.navigate(ACCOUNT)); return; }
        if(!note.offered) return;
        LinearLayout services=page.group(t("正在使用的服务","Service in use")); boolean inUse=note.inUse(own.enabled);
        page.choice(services,t("犀术AI","XSIME AI"),t("来自已登录的账号","From the signed-in account")+"\n"+note.model,"ai.service.builtIn",inUse,() -> { builtIn.choose(true); page.redraw(); });
        if(own.enabled) page.choice(services,Uri.parse(own.baseURL).getHost(),own.model,"ai.service.own",!inUse,() -> { builtIn.choose(false); page.redraw(); });
    }

    // 服务与账号

    void account() {
        UserAccount.State state=drawn=account.state(); boolean zh=page.chinese();
        // First, because the signed-in page is longer than the screen.
        if(state.error!=null) { LinearLayout group=page.group(); TextView message=page.text(state.error,16,red(),false); message.setTag("service.error"); message.setPadding(page.dp(16),page.dp(16),page.dp(16),page.dp(16)); message.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); group.addView(message); }
        if(state.signedIn()) signedIn(state); else if(!unknown(state)) signedOut(state);
        if(state.busy && !state.signingIn()) disable(page.content);
    }
    static int orange(boolean dark) { return dark?0xFFFFB74D:0xFFB45309; }
    static int red(boolean dark) { return dark?0xFFFF8A80:0xFFC62828; }
    private int red() { return red(page.dark()); }
    private static void disable(View view) {
        if("settings.back".equals(view.getTag())) return;
        if(view.isClickable()) { view.setEnabled(false); view.setAlpha(0.5f); }
        else if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) disable(((ViewGroup)view).getChildAt(i));
    }
    private void signedOut(UserAccount.State state) {
        if(state.deleted) { LinearLayout group=page.group(); page.paragraph(group,t("账号已注销。本机数据没有变化。","The account was deleted. Data on this device is unchanged.")); group.setTag("service.deleted"); }
        LinearLayout group=page.group(); LinearLayout inside=page.column(); inside.setPadding(page.dp(16),page.dp(16),page.dp(16),page.dp(16)); group.addView(inside);
        LinearLayout top=new LinearLayout(page); top.setGravity(Gravity.CENTER_VERTICAL); View symbol=page.icon(state.official?KeyboardIcon.MAGIC_WAND:KeyboardIcon.PERSON,page.accent,24); ((LinearLayout.LayoutParams)symbol.getLayoutParams()).setMarginEnd(page.dp(16)); top.addView(symbol);
        // A server of the user's own has neither 犀术AI nor members.
        LinearLayout labels=page.column(); labels.addView(page.text(state.official?t("犀术AI","XSIME AI"):t("犀术IME 账号","XSIME account"),17,page.ink,true)); TextView detail=page.text(state.official?t("登录后，键盘里直接能用，不用填 API Key。","Once signed in, it works in the keyboard. No API key needed."):words().optString("ownServerPitch"),14,page.secondary,false); detail.setTag("service.pitch"); detail.setPadding(0,page.dp(4),0,0); labels.addView(detail);
        top.addView(labels,new LinearLayout.LayoutParams(0,-2,1)); inside.addView(top); inside.addView(page.space(6));
        TextView button=page.button(inside,state.signingIn()?t("正在等待登录…","Waiting for sign-in…"):t("登录或注册","Sign in or register"),"service.signIn",true,() -> account.signIn(page));
        if(state.signingIn() || state.busy) { button.setEnabled(false); button.setAlpha(0.5f); }
        // A browser does not say when it is closed.
        if(state.signingIn()) page.button(inside,t("取消","Cancel"),"service.signIn.cancel",false,account::cancelSignIn);
        page.note(state.signedOutNote!=null?state.signedOutNote:words().optString("signedOutNote"));
        server(state);
    }
    /** 服务器地址: the official service, or a server of the user's own. */
    private void server(UserAccount.State state) {
        if(state.serverValue.isEmpty() || words().optString("serverTitle").isEmpty()) return;
        page.row(page.group(t("服务器","Server")),null,words().optString("serverTitle"),null,state.serverValue,"service.server",() -> changeServer(account.state()));
    }
    private void changeServer(UserAccount.State state) {
        if(serverQuestion!=null && serverQuestion.isShowing()) return;
        org.json.JSONObject words=words(); String title=words.optString("serverTitle");
        EditText field=new EditText(page); field.setSingleLine(true); field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI); field.setHint(words.optString("serverPlaceholder")); field.setContentDescription(title); field.setTag("service.server.field");
        // The address in use, for a change of one digit. Nothing for the official service: that is what an empty field means.
        if(!state.official) { field.setText(state.serverAddress); field.setSelection(field.length()); }
        FrameLayout frame=new FrameLayout(page); frame.setPadding(page.dp(20),0,page.dp(20),0); frame.addView(field);
        // Whoever is signed in is told first what a change does.
        String message=words.optString("serverNote")+(state.signedIn()?"\n\n"+words.optString("serverChangeWarning"):"");
        serverField=field; serverQuestion=new android.app.AlertDialog.Builder(page).setTitle(title).setMessage(message).setView(frame).setNegativeButton(t("取消","Cancel"),null)
                .setPositiveButton(words.optString("serverSave"),(dialog,which) -> account.useServer(field.getText().toString(),done -> { if(done) page.redraw(); else notChanged(); }))
                .setOnDismissListener(dialog -> { serverQuestion=null; serverField=null; }).show();
    }
    /** Why the address stays as it was. Said on its own and then forgotten: nothing has gone wrong with the account. */
    private void notChanged() {
        UserAccount.State state=account.state(); if(state.error==null) { page.redraw(); return; }
        say(t("没有更改","Not changed"),state.error); account.clearError();
    }
    private void signedIn(UserAccount.State state) {
        LinearLayout who=page.group(); String host=state.accountPage==null?null:Uri.parse(state.accountPage).getHost();
        LinearLayout row=page.row(who,KeyboardIcon.PERSON,state.name.isEmpty()?t("已登录","Signed in"):state.name,host==null?null:t(host+" 的账号","Account of "+host),null,"service.account",null); row.setFocusable(true);
        // Shown to members only: an ordinary account sees no row.
        if(state.member) { page.divider(who,false); LinearLayout line=new LinearLayout(page); line.setGravity(Gravity.CENTER_VERTICAL); line.setPadding(page.dp(16),page.dp(12),page.dp(16),page.dp(12)); line.setMinimumHeight(page.dp(52)); line.setTag("service.membership"); line.addView(badge(),new LinearLayout.LayoutParams(-2,-2)); TextView until=page.text(state.membership,15,page.secondary,false); until.setGravity(Gravity.END); line.addView(until,new LinearLayout.LayoutParams(0,-2,1)); line.setContentDescription(t("会员","Member")+", "+state.membership); who.addView(line); }
        if(state.accountPage!=null) page.row(who,null,state.hasPassword?t("在浏览器里管理账号（改密码）","Manage the account in a browser (password)"):t("在浏览器里管理账号（添加邮箱和密码）","Manage the account in a browser (add an email and password)"),null,null,"service.manage",() -> browse(state.accountPage));
        if(state.aiOffered && state.benefit!=null) page.note(state.benefit);
        if(state.aiOffered) {
            LinearLayout ai=page.group(t("犀术AI","XSIME AI")); for(UserAccount.Allowance allowance:state.allowance) allowance(ai,allowance);
            if(state.allowance.isEmpty() && state.none!=null) page.paragraph(ai,state.none); if(state.allowanceNote!=null) page.note(state.allowanceNote);
            page.paragraph(page.group(t("犀术AI 使用的模型","The model behind XSIME AI")),state.model);
            page.toggle(page.group(),t("用作键盘的 AI 服务","Use as the keyboard's AI service"),"service.ai.use",new OpenAiSettings(page).snapshot().builtIn,builtIn::choose);
        } else if(state.official && state.aiKnown && state.none!=null) { LinearLayout ai=page.group(t("犀术AI","XSIME AI")); page.paragraph(ai,state.none); ai.setTag("service.ai.none"); }
        if(state.improvement!=null) { page.toggle(page.group(),words().optString("improveName"),"service.ai.improve",wanted==null?state.improvement:wanted,this::improve); page.note(words().optString("improveNote")); }
        // What belongs to 犀术AI is the official service's alone.
        if(state.official) {
            LinearLayout conversations=page.group();
            page.row(conversations,null,t("《隐私说明》","Privacy notice"),null,null,"service.ai.notice",() -> browse(state.privacyPage==null?PRIVACY:state.privacyPage));
            page.row(conversations,null,t("举报犀术AI 的回答","Report an XSIME AI answer"),null,null,"service.ai.report",this::report);
            page.row(conversations,null,words().optString("deleteConversations"),null,null,"service.ai.forget",this::forget);
        }
        server(state);
        page.row(page.group(),null,t("退出登录","Sign out"),null,null,"service.signOut",() -> page.confirm(t("退出登录？","Sign out?"),t("退出后会解除配对，还没收到的文字会丢失。词库和设置不受影响。","This unpairs the phone, and text not yet received is lost. Dictionaries and settings stay."),t("退出登录","Sign out"),account::signOut));
        page.row(page.group(),null,t("注销账号…","Delete account…"),null,null,"service.delete",() -> { stillThere=false; account.clearError(); page.navigate(DELETE); });
        page.note(t("永久删除这个账号。","Deletes this account for good."));
    }
    /** A question has to fit in every period, so the one that has run out is the one that stands out. */
    private void allowance(LinearLayout group,UserAccount.Allowance allowance) {
        page.divider(group,false); LinearLayout line=page.column(); line.setPadding(page.dp(16),page.dp(12),page.dp(16),page.dp(12)); LinearLayout top=new LinearLayout(page); top.setOrientation(large()?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
        TextView title=page.text(allowance.title,17,page.ink,false),count=page.text(allowance.count,15,page.secondary,false); top.addView(title,large()?new LinearLayout.LayoutParams(-1,-2):new LinearLayout.LayoutParams(0,-2,1)); top.addView(count); line.addView(top);
        boolean isLeft=allowance.remaining>0; int orange=orange(page.dark());
        ProgressBar bar=new ProgressBar(page,null,android.R.attr.progressBarStyleHorizontal); bar.setMax(Math.max(1,allowance.limit)); bar.setProgress(Math.max(0,Math.min(allowance.remaining,allowance.limit))); bar.setProgressTintList(ColorStateList.valueOf(isLeft?page.accent:orange)); bar.setProgressBackgroundTintList(ColorStateList.valueOf(isLeft?page.secondary:orange)); bar.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,page.dp(6)); frame.topMargin=page.dp(8); line.addView(bar,frame);
        if(allowance.reset!=null) { TextView reset=page.text(allowance.reset,13,isLeft?page.secondary:orange,false); reset.setPadding(0,page.dp(6),0,0); line.addView(reset); }
        group.addView(line,new LinearLayout.LayoutParams(-1,-2));
    }
    private org.json.JSONObject words() { return account.words(); }
    private void browse(String url) { if(!UserAccount.open(page,url)) page.message(t("没有可用的浏览器","No browser is available.")); }
    private void improve(boolean on) {
        wanted=on; account.improve(on,done -> { wanted=null; if(!done) tell(on?t("没有打开","Not turned on"):t("没有关掉","Not turned off")); else page.redraw(); });
    }
    private void forget() {
        org.json.JSONObject question=words().optJSONObject("deleteConversationsQuestion"),after=words().optJSONObject("conversationsDeleted"); if(question==null || after==null) return;
        page.confirm(question.optString("title"),question.optString("text"),t("删除","Delete"),() -> account.forgetConversations(done -> { if(done) say(after.optString("title"),after.optString("text")); else tell(t("没有删除","Not deleted")); }));
    }
    /** Why something did not happen, said on its own: the page shows errors at its top, which may be out of sight. */
    private void tell(String title) {
        UserAccount.State state=account.state(); page.redraw(); if(!state.signedIn() || state.error==null) return;
        say(title,state.error); account.clearError();
    }
    private void say(String title,String text) { if(!page.isFinishing() && !page.isDestroyed()) new android.app.AlertDialog.Builder(page).setTitle(title).setMessage(text).setPositiveButton(t("好","OK"),null).show(); }
    /** Opens an empty message: what was asked and answered is left for the user to add. */
    private void report() {
        Intent mail=new Intent(Intent.ACTION_SENDTO,Uri.parse("mailto:"+SetupActivity.CONTACT)).putExtra(Intent.EXTRA_SUBJECT,t("举报犀术AI 的回答","Report an XSIME AI answer"));
        try { page.startActivity(mail); }
        catch(android.content.ActivityNotFoundException none) { say(t("没有可用的邮件应用","No email app is available."),t("请把问题和回答写信发到 "+SetupActivity.CONTACT+"。","Please write to "+SetupActivity.CONTACT+" with the question and the answer.")); }
    }

    // 注销账号

    void delete() {
        UserAccount.State state=drawn=account.state(); if(!state.signedIn()) { page.leave(DELETE); return; }
        LinearLayout what=page.group(); page.row(what,null,t("账号","Account"),state.name.isEmpty()?null:state.name,null,"service.delete.account",null); page.divider(what,false); page.paragraph(what,words().optString("deleteConsequences"));
        LinearLayout act=page.group(); controls=act;
        if(state.hasPassword) {
            password=page.aiField(act,t("密码","Password"),"","service.delete.password",true);
            confirm=page.button(page.content,t("永久注销","Delete for good"),"service.delete.confirm",false,() -> { String typed=password.getText().toString(); if(!typed.isEmpty()) account.deleteAccount(typed,done -> { if(!page.shownPage().equals(DELETE)) leftDelete(); else if(password!=null) password.setText(""); }); });
            page.watch(password,value -> progress());
        } else {
            password=null; if(state.accountPage!=null) page.row(act,null,t("打开账号页","Open the account page"),null,null,"service.delete.openPage",() -> browse(state.accountPage));
            confirm=page.button(page.content,t("我已注销","I have deleted it"),"service.delete.confirmOnSite",false,() -> { stillThere=false; account.confirmDeleted(done -> { stillThere=!done && account.state().error==null; progress(); }); });
            page.note(words().optString("deleteOnSiteSteps"));
        }
        confirm.setTextColor(red()); confirm.setBackground(page.shape((red()&0x00FFFFFF)|0x1F000000,14));
        trouble=page.text("",14,red(),false); trouble.setTag("service.delete.error"); trouble.setPadding(page.dp(16),page.dp(12),page.dp(16),0); trouble.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); page.content.addView(trouble); progress();
    }
    /** What went wrong with deleting is said there only. The end of the sign-in is said everywhere. */
    void leftDelete() { UserAccount.State state=account.state(); if(state.signedIn() && state.error!=null) account.clearError(); }
    private void progress() {
        if(!page.shownPage().equals(DELETE) || trouble==null) return;
        UserAccount.State state=account.state(); trouble.setText(state.error!=null?state.error:stillThere?words().optString("stillThere"):"");
        boolean ready=!state.busy && (password==null || password.length()>0); confirm.setEnabled(ready); confirm.setAlpha(ready?1:0.5f); if(password!=null) password.setEnabled(!state.busy);
    }
}
