package org.scholay.rimes.android;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.scholay.rimes.core.Apng;

/** Decoded pictures of one pet movement. Only the pet in use is kept in memory. */
final class PetClip {
    private static final ExecutorService READER=Executors.newSingleThreadExecutor(task -> { Thread thread=new Thread(task,"RIMES-pets"); thread.setDaemon(true); thread.setPriority(Thread.MIN_PRIORITY); return thread; });
    private static final Map<String,Map<String,PetClip>> CACHE=new LinkedHashMap<String,Map<String,PetClip>>() {
        @Override protected boolean removeEldestEntry(Map.Entry<String,Map<String,PetClip>> eldest) { return size()>1; }
    };
    final List<Bitmap> pictures=new ArrayList<>(); final List<Integer> millis=new ArrayList<>();
    static String[] movements(String theme) { return theme.equals("rhino")?new String[]{"rhino-stand","rhino-walk","rhino-sit","rhino-wait","rhino-run","rhino-cheer","rhino-jump","rhino-sigh"}:theme.startsWith("noto-")?new String[]{theme}:new String[0]; }
    static boolean moves(String theme) { return movements(theme).length>0; }
    /** Null until the pictures are ready; then the waiting pet is told once, on the main thread. */
    static Map<String,PetClip> of(Context context,String theme,Runnable ready) {
        synchronized(CACHE) { Map<String,PetClip> known=CACHE.get(theme); if(known!=null) return known.isEmpty()?null:known; }
        Context app=context.getApplicationContext(); android.os.Handler main=new android.os.Handler(android.os.Looper.getMainLooper());
        READER.execute(() -> {
            synchronized(CACHE) { Map<String,PetClip> known=CACHE.get(theme); if(known!=null) { if(!known.isEmpty()) main.post(ready); return; } }
            Map<String,PetClip> clips=new LinkedHashMap<>(); try { for(String name:movements(theme)) clips.put(name,read(app,name)); } catch(Exception | OutOfMemoryError unreadable) { clips.clear(); }
            synchronized(CACHE) { CACHE.put(theme,clips); } if(!clips.isEmpty()) main.post(ready);
        });
        return null;
    }
    static PetClip read(Context context,String name) throws Exception {
        ByteArrayOutputStream bytes=new ByteArrayOutputStream(); try(InputStream in=context.getAssets().open(name+".png")) { byte[] block=new byte[16384]; int n; while((n=in.read(block))!=-1) bytes.write(block,0,n); }
        Apng file=Apng.read(bytes.toByteArray()); PetClip clip=new PetClip(); Bitmap before=null;
        for(Apng.Frame frame:file.frames) {
            Bitmap part=BitmapFactory.decodeByteArray(frame.png,0,frame.png.length),whole;
            if(frame.x==0 && frame.y==0 && part.getWidth()==file.width && part.getHeight()==file.height) whole=part;
            else {
                whole=before==null?Bitmap.createBitmap(file.width,file.height,Bitmap.Config.ARGB_8888):before.copy(Bitmap.Config.ARGB_8888,true); android.graphics.Paint replace=new android.graphics.Paint(); replace.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.SRC));
                new Canvas(whole).drawBitmap(part,frame.x,frame.y,replace);
            }
            clip.pictures.add(whole); clip.millis.add(frame.millis); before=whole;
        }
        return clip;
    }
}
