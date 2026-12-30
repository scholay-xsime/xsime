package org.scholay.rimes.android;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CountDownLatch;
import org.json.JSONArray;
import org.json.JSONObject;

/** The account service as far as the app uses it, on this phone alone. Every account in it is invented. */
final class PracticeSite implements AutoCloseable {
    static final String EMAIL="practice@example.test",PASSWORD="practice-only-password";
    private final ServerSocket socket=new ServerSocket(0,16,InetAddress.getByName("127.0.0.1"));
    final String address="http://127.0.0.1:"+socket.getLocalPort();
    final List<String> requests=new CopyOnWriteArrayList<>();
    final List<JSONObject> questions=new CopyOnWriteArrayList<>();
    /** Every header line that came in. */
    final List<String> headers=new CopyOnWriteArrayList<>();
    volatile boolean member=true,hasPassword=true,improve=true,ended,failing,noAllowance;
    /** Answers stop halfway. */
    volatile boolean cut;
    /** What is left of today's 40 questions. */
    volatile int left=40;
    volatile String refusal;
    /** Said in the middle of an answer, when the status was good already. */
    volatile String refusalHalfway;
    /** Holds everything; only what is asked about the allowance; an answer after its first piece. */
    volatile CountDownLatch hold,holdAllowance,holdAnswer;

    /** How many connections are open on which the service tells of news. */
    final java.util.concurrent.atomic.AtomicInteger listening=new java.util.concurrent.atomic.AtomicInteger();

    /** What this phone said of itself. There is never another device here: that takes two programs. */
    volatile String record;

    PracticeSite() throws IOException {
        Thread thread=new Thread(() -> {
            while(!socket.isClosed()) try { Socket one=socket.accept(); Thread answer=new Thread(() -> answer(one)); answer.setDaemon(true); answer.start(); } catch(IOException closed) { return; }
        }); thread.setDaemon(true); thread.start();
    }
    @Override public void close() throws IOException { for(CountDownLatch held:new CountDownLatch[]{hold,holdAllowance,holdAnswer}) if(held!=null) held.countDown(); socket.close(); }
    int asked(String route) { int count=0; for(String request:requests) if(request.equals(route)) count++; return count; }

    private void answer(Socket one) {
        try(Socket client=one; InputStream input=new BufferedInputStream(client.getInputStream()); OutputStream output=client.getOutputStream()) {
            String[] first=line(input).split(" "); int length=0;
            for(String header=line(input);!header.isEmpty();header=line(input)) { headers.add(header); if(header.toLowerCase(java.util.Locale.ROOT).startsWith("content-length:")) length=Integer.parseInt(header.substring(15).trim()); }
            byte[] body=new byte[length]; for(int at=0;at<length;) { int count=input.read(body,at,length-at); if(count<0) return; at+=count; }
            String route=first[0]+" "+first[1].split("\\?")[0]; requests.add(route);
            await(hold);
            JSONObject json=length==0?new JSONObject():new JSONObject(new String(body,StandardCharsets.UTF_8));
            if(failing) reply(output,500,error("internal_error")); else route(output,route,json);
        } catch(Exception gone) { /* The app hung up, which it may. */ }
    }
    private static void await(CountDownLatch held) throws InterruptedException { if(held!=null) held.await(); }
    private void route(OutputStream output,String route,JSONObject json) throws Exception {
        boolean over=ended && !route.endsWith("/revoke") && !json.optString("grantType").equals("authorization_code");
        if(over) { reply(output,401,error(route.endsWith("/token")?"account_grant_invalid":"account_token_invalid")); return; }
        switch(route) {
            case "POST /api/account/token": reply(output,200,new JSONObject().put("tokenType","Bearer").put("accessToken","practice-access").put("expiresIn",3600).put("refreshToken","practice-refresh").put("account",account())); break;
            case "GET /api/account/me": reply(output,200,new JSONObject().put("account",account())); break;
            case "POST /api/account/token/revoke": reply(output,200,new JSONObject()); break;
            case "POST /api/account/improve": improve=json.optBoolean("agree"); reply(output,200,new JSONObject().put("improve",improve)); break;
            case "POST /api/account/delete": if(PASSWORD.equals(json.optString("password"))) reply(output,200,new JSONObject().put("deleted",true)); else reply(output,403,error("account_wrong_password")); break;
            case "GET /api/ai/session": await(holdAllowance); if(noAllowance) reply(output,500,error("internal_error")); else reply(output,200,session()); break;
            case "POST /api/ai/v1/messages":
                if(json.optString("conversation_consent").equals("withdrawn")) { reply(output,200,new JSONObject().put("conversations","deleted")); break; }
                questions.add(json);
                if(refusal!=null) { reply(output,429,error(refusal)); break; }
                head(output,200,"text/event-stream"); event(output,"第一句，"); await(holdAnswer); if(refusalHalfway!=null) { output.write(("event: error\ndata: "+error(refusalHalfway).put("type","error")+"\n\n").getBytes(StandardCharsets.UTF_8)); output.flush(); break; } Thread.sleep(150); event(output,"第二句。"); if(cut) break; output.write("event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\nevent: message_stop\ndata: {\"type\":\"message_stop\"}\n\n".getBytes(StandardCharsets.UTF_8)); output.flush(); break;
            case "POST /api/account/device": record=json.getString("signedRecord"); reply(output,200,new JSONObject()); break;
            case "GET /api/account/devices": reply(output,200,new JSONObject().put("account","practice").put("devices",record==null?new JSONArray():new JSONArray().put(new JSONObject().put("signedRecord",record).put("lastSeenAt",JSONObject.NULL).put("current",true)))); break;
            case "GET /api/relay/inbox": reply(output,200,new JSONObject().put("envelopes",new JSONArray()).put("more",false)); break;
            case "POST /api/relay/ack": reply(output,200,new JSONObject()); break;
            case "GET /api/storage/changes": reply(output,200,new JSONObject().put("epoch",1).put("changes",new JSONArray()).put("cursor","0").put("more",false)); break;
            case "GET /api/account/events":
                head(output,200,"text/event-stream"); output.write("event: ready\ndata: {}\n\n".getBytes(StandardCharsets.UTF_8)); output.flush();
                listening.incrementAndGet(); try { while(!socket.isClosed()) { Thread.sleep(200); output.write(": still here\n\n".getBytes(StandardCharsets.UTF_8)); output.flush(); } } finally { listening.decrementAndGet(); } break;
            default: reply(output,404,error("not_found"));
        }
    }
    private JSONObject account() throws Exception {
        return new JSONObject().put("email",hasPassword?EMAIL:JSONObject.NULL)
                .put("identities",hasPassword?new JSONArray():new JSONArray().put(new JSONObject().put("platform","github").put("label","practice-user")))
                .put("membership",member?new JSONObject().put("plan","member").put("until",JSONObject.NULL).put("entitlements",new JSONArray().put("ai").put("relay").put("sync")):JSONObject.NULL).put("improve",improve);
    }
    private JSONObject session() throws Exception {
        if(!member) return new JSONObject().put("signedIn",true).put("limit",0).put("remaining",0).put("windows",new JSONArray());
        return new JSONObject().put("signedIn",true).put("limit",40).put("remaining",left).put("windows",new JSONArray()
                .put(window("fiveHours",40,left,3*3600)).put(window("day",100,60+left,9*3600)).put(window("week",400,300,4*86400)))
                .put("disclosure",new JSONObject().put("model","练习模型").put("filing","Practice-0001"));
    }
    private static JSONObject window(String period,int limit,int remaining,int seconds) throws Exception {
        return new JSONObject().put("period",period).put("limit",limit).put("remaining",remaining).put("resetsAt",java.time.Instant.now().plusSeconds(seconds).truncatedTo(java.time.temporal.ChronoUnit.MILLIS).toString());
    }
    private static JSONObject error(String code) throws Exception { return new JSONObject().put("error",new JSONObject().put("code",code).put("message",code)); }
    private static void event(OutputStream output,String text) throws Exception {
        String data=new JSONObject().put("type","content_block_delta").put("delta",new JSONObject().put("type","text_delta").put("text",text)).toString();
        output.write(("event: content_block_delta\ndata: "+data+"\n\n").getBytes(StandardCharsets.UTF_8)); output.flush();
    }
    private static void reply(OutputStream output,int status,JSONObject json) throws IOException { head(output,status,"application/json"); output.write(json.toString().getBytes(StandardCharsets.UTF_8)); output.flush(); }
    private static void head(OutputStream output,int status,String type) throws IOException { output.write(("HTTP/1.1 "+status+" Practice\r\nContent-Type: "+type+"\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.UTF_8)); output.flush(); }
    private static String line(InputStream input) throws IOException {
        ByteArrayOutputStream line=new ByteArrayOutputStream(); int value;
        while((value=input.read())!='\n') { if(value<0) throw new IOException("closed"); if(value!='\r') line.write(value); }
        return new String(line.toByteArray(),StandardCharsets.UTF_8);
    }
}
