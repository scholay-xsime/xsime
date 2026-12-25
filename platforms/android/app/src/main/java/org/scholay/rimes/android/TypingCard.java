package org.scholay.rimes.android;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentProvider;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.util.AtomicFile;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import org.json.JSONObject;
import org.scholay.rimes.core.TypingStats;

/**
 * The typing-stats picture and the one copy a person chose to keep. It holds figures only, never
 * typed text, and stays in the app's private, not backed-up folder until it is shared on purpose.
 */
final class TypingCard {
    static final int SIZE=1024;
    private static final int INK=0xFF292B2B,IVORY=0xFFF7F5ED,GRAY=0xFFE0E3E0,ORANGE=0xFFFF7D3D;
    private TypingCard() {}

    // MARK: Picture, eight columns by eight rows, as on the iPhone
    static byte[] render(TypingStats.Figures stats,String product,boolean chinese) throws IOException {
        Bitmap bitmap=Bitmap.createBitmap(SIZE,SIZE,Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas=new Canvas(bitmap); canvas.drawColor(IVORY); Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.SUBPIXEL_TEXT_FLAG);
            block(canvas,paint,0,0,8,1,INK);
            text(canvas,paint,product,60,92,300,54,true,IVORY,false);
            text(canvas,paint,chinese?"免费开源输入法":"FREE & OPEN SOURCE",398,92,566,28,true,IVORY,true);
            metric(canvas,paint,0,1,4,3,ORANGE,String.valueOf(stats.characters),chinese?"总字数":"CHARACTERS",chinese?"字":"characters",140);
            metric(canvas,paint,4,1,4,3,IVORY,TypingStats.number(stats.average,0),chinese?"平均速度":"AVERAGE",chinese?"字 / 分钟":"characters / min",140);
            metric(canvas,paint,0,4,3,3,IVORY,TypingStats.number(stats.peak,0),chinese?"峰值速度":"PEAK",chinese?"字 / 分钟":"characters / min",106);
            metric(canvas,paint,3,4,3,3,GRAY,TypingStats.number(stats.codeLength,2),chinese?"平均码长":"KEYS / CHAR",chinese?"键 / 字":"keys / character",106);
            metric(canvas,paint,6,4,2,3,ORANGE,TypingStats.number(stats.keysPerSecond,1),chinese?"击键频率":"KEY RATE",chinese?"键 / 秒":"keys / sec",90);
            block(canvas,paint,0,7,8,1,IVORY); text(canvas,paint,TypingStats.LINK.substring(8),60,932,904,44,true,INK,false);
            paint.setStyle(Paint.Style.STROKE); paint.setColor(INK); paint.setStrokeWidth(6); canvas.drawRect(32,32,992,992,paint);
            ByteArrayOutputStream out=new ByteArrayOutputStream();
            if(!bitmap.compress(Bitmap.CompressFormat.PNG,100,out)) throw new IOException("图片生成失败，请重试");
            return out.toByteArray();
        } finally { bitmap.recycle(); }
    }
    private static void block(Canvas canvas,Paint paint,int column,int row,int columns,int rows,int color) {
        float x=32+column*120,y=32+row*120; paint.setStyle(Paint.Style.FILL); paint.setColor(color); canvas.drawRect(x,y,x+columns*120,y+rows*120,paint);
        paint.setStyle(Paint.Style.STROKE); paint.setColor(INK); paint.setStrokeWidth(3); canvas.drawRect(x,y,x+columns*120,y+rows*120,paint); paint.setStyle(Paint.Style.FILL);
    }
    private static void metric(Canvas canvas,Paint paint,int column,int row,int columns,int rows,int color,String value,String label,String unit,float size) {
        block(canvas,paint,column,row,columns,rows,color); float x=32+column*120+26,y=32+row*120,width=columns*120-52;
        text(canvas,paint,label,x,y+46,width,28,true,INK,false); text(canvas,paint,value,x,y+167,width,size,true,INK,false); text(canvas,paint,unit,x,y+rows*120-54,width,25,false,INK,false);
    }
    /** One line, centred on `middle`, made smaller until it fits. */
    private static void text(Canvas canvas,Paint paint,String value,float x,float middle,float width,float size,boolean medium,int color,boolean right) {
        paint.setTypeface(Typeface.create(medium?"sans-serif-medium":"sans-serif",Typeface.NORMAL)); paint.setTextSize(size); paint.setColor(color);
        float measured=paint.measureText(value); if(measured>width) { paint.setTextSize(Math.max(8,size*width/measured)); measured=paint.measureText(value); }
        canvas.drawText(value,right?x+width-measured:x,middle-(paint.ascent()+paint.descent())/2,paint);
    }

    // MARK: The kept card
    private static File folder(Context context) { return new File(context.getNoBackupFilesDir(),"typing-cards"); }
    static File picture(Context context) { return new File(folder(context),"latest.png"); }
    private static File record(Context context) { return new File(folder(context),"latest.json"); }
    static void save(Context context,byte[] png,TypingStats.Figures figures) throws IOException {
        validate(png); Files.createDirectories(folder(context).toPath());
        // Figures of an earlier card never stay behind to describe this one.
        new AtomicFile(record(context)).delete(); write(picture(context),png);
        try {
            JSONObject json=new JSONObject().put("characters",figures.characters).put("savedAt",java.time.Instant.now().toString());
            put(json,"average",figures.average); put(json,"peak",figures.peak); put(json,"codeLength",figures.codeLength); put(json,"keysPerSecond",figures.keysPerSecond);
            write(record(context),json.toString().getBytes(StandardCharsets.UTF_8));
        } catch(org.json.JSONException error) { throw new IOException("统计数字无法保存",error); }
    }
    private static void put(JSONObject json,String key,double value) throws org.json.JSONException { if(!Double.isNaN(value)) json.put(key,value); }
    private static void write(File file,byte[] data) throws IOException {
        AtomicFile atomic=new AtomicFile(file); FileOutputStream out=atomic.startWrite();
        try { out.write(data); atomic.finishWrite(out); } catch(IOException error) { atomic.failWrite(out); throw error; }
    }
    /** Figures of the kept card, or null when none was kept. */
    static TypingStats.Figures figures(Context context) {
        try {
            JSONObject json=new JSONObject(new String(new AtomicFile(record(context)).readFully(),StandardCharsets.UTF_8));
            return new TypingStats.Figures(json.getInt("characters"),json.optDouble("average"),json.optDouble("peak"),json.optDouble("codeLength"),json.optDouble("keysPerSecond"));
        } catch(IOException | org.json.JSONException missing) { return null; }
    }
    static byte[] load(Context context) throws IOException {
        File file=picture(context); if(!file.isFile()) return null;
        if(file.length()>8*1024*1024) throw new IOException("统计图片无法读取，请从键盘重新生成");
        byte[] png=Files.readAllBytes(file.toPath()); validate(png); return png;
    }
    static void remove(Context context) { new AtomicFile(record(context)).delete(); new AtomicFile(picture(context)).delete(); }
    private static void validate(byte[] png) throws IOException {
        BitmapFactory.Options bounds=new BitmapFactory.Options(); bounds.inJustDecodeBounds=true;
        if(png!=null && png.length<=8*1024*1024) BitmapFactory.decodeByteArray(png,0,png.length,bounds);
        if(bounds.outWidth!=SIZE || bounds.outHeight!=SIZE || !"image/png".equals(bounds.outMimeType)) throw new IOException("统计图片无法读取，请从键盘重新生成");
    }

    // MARK: Leaving the app, always by an explicit tap
    /** Android 10 and later let an app add its own picture without any permission. */
    static boolean gallery() { return Build.VERSION.SDK_INT>=29; }
    @android.annotation.TargetApi(29)
    static void saveToGallery(Context context,byte[] png) throws IOException {
        ContentResolver resolver=context.getContentResolver(); ContentValues values=new ContentValues();
        values.put(MediaStore.Images.Media.DISPLAY_NAME,"XSIME-typing-"+System.currentTimeMillis()+".png"); values.put(MediaStore.Images.Media.MIME_TYPE,"image/png");
        values.put(MediaStore.Images.Media.RELATIVE_PATH,"Pictures/XSIME"); values.put(MediaStore.Images.Media.IS_PENDING,1);
        Uri item=resolver.insert(MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY),values);
        if(item==null) throw new IOException("无法保存到相册");
        try(OutputStream out=resolver.openOutputStream(item)) { if(out==null) throw new IOException("无法保存到相册"); out.write(png); }
        catch(IOException error) { resolver.delete(item,null,null); throw error; }
        values.clear(); values.put(MediaStore.Images.Media.IS_PENDING,0); resolver.update(item,values,null,null);
    }
    static Uri uri(Context context) { return Uri.parse("content://"+context.getPackageName()+".typingcard/latest.png"); }
    static void copyPicture(Context context) {
        context.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newUri(context.getContentResolver(),"typing card",uri(context)));
    }
    static void copyText(Context context,String text) { context.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("typing stats",text)); }

    /** Read-only access to the kept card for the app a person shares it with; not exported. */
    public static final class Provider extends ContentProvider {
        @Override public boolean onCreate() { return true; }
        private File file(Uri uri) throws FileNotFoundException {
            File file=getContext()==null || !"/latest.png".equals(uri.getPath())?null:picture(getContext());
            if(file==null || !file.isFile()) throw new FileNotFoundException("No typing card"); return file;
        }
        @Override public String getType(Uri uri) { return "image/png"; }
        @Override public ParcelFileDescriptor openFile(Uri uri,String mode) throws FileNotFoundException {
            if(!"r".equals(mode)) throw new SecurityException("Read-only"); return ParcelFileDescriptor.open(file(uri),ParcelFileDescriptor.MODE_READ_ONLY);
        }
        @Override public Cursor query(Uri uri,String[] projection,String selection,String[] arguments,String order) {
            MatrixCursor cursor=new MatrixCursor(new String[]{OpenableColumns.DISPLAY_NAME,OpenableColumns.SIZE});
            try { cursor.addRow(new Object[]{"XSIME-typing-card.png",file(uri).length()}); } catch(FileNotFoundException missing) { /* An empty result. */ }
            return cursor;
        }
        @Override public Uri insert(Uri uri,ContentValues values) { throw new UnsupportedOperationException(); }
        @Override public int delete(Uri uri,String selection,String[] arguments) { throw new UnsupportedOperationException(); }
        @Override public int update(Uri uri,ContentValues values,String selection,String[] arguments) { throw new UnsupportedOperationException(); }
    }
}
