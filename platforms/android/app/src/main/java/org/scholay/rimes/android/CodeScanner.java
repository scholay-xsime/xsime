package org.scholay.rimes.android;

import android.annotation.SuppressLint;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.ImageFormat;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.util.Size;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.widget.FrameLayout;
import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.function.Consumer;

/**
 * Shows what the back camera sees, and reads a QR code from it. No picture is kept or passed on.
 * The camera is on only while this view is in a window.
 */
final class CodeScanner extends FrameLayout implements TextureView.SurfaceTextureListener {
    /** Enough for a code on a screen half a metre away, and small enough to read several times a second. */
    private static final int WIDTH=1280,HEIGHT=960;
    private final TextureView preview;
    private final Consumer<String> found;
    private final Runnable unavailable;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final CodeReader codes=new CodeReader();
    /** Null while nothing is shown. Everything of the camera's happens on it. */
    private HandlerThread thread;
    private Handler camera;
    private CameraDevice device;
    private ImageReader images;
    private Size size;
    private boolean done;

    static boolean hasCamera(Context context) { return context.getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY); }

    /** @param found on the main thread, once. @param unavailable when the camera cannot be used now. */
    CodeScanner(Context context,Consumer<String> found,Runnable unavailable) {
        super(context); this.found=found; this.unavailable=unavailable; setBackgroundColor(0xFF000000);
        preview=new TextureView(context); preview.setSurfaceTextureListener(this); addView(preview,new LayoutParams(-1,-1)); addView(new Frame(context),new LayoutParams(-1,-1));
    }
    /** Where to hold the code. */
    private static final class Frame extends View {
        private final Paint line=new Paint(Paint.ANTI_ALIAS_FLAG); private final RectF box=new RectF();
        Frame(Context context) { super(context); line.setStyle(Paint.Style.STROKE); line.setColor(0xFFFFFFFF); line.setStrokeWidth(4*getResources().getDisplayMetrics().density); }
        @Override protected void onDraw(Canvas canvas) {
            float side=Math.min(getWidth(),getHeight())*0.64f,x=(getWidth()-side)/2,y=getHeight()*0.45f-side/2,radius=28*getResources().getDisplayMetrics().density;
            box.set(x,y,x+side,y+side); canvas.drawRoundRect(box,radius,radius,line);
        }
    }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture surface,int width,int height) { open(surface); }
    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture surface,int width,int height) { fit(); }
    @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture surface) { close(); return true; }
    @Override public void onSurfaceTextureUpdated(SurfaceTexture surface) {}
    /** The app is left: the camera belongs to others then. */
    @Override protected void onWindowVisibilityChanged(int visibility) {
        super.onWindowVisibilityChanged(visibility);
        if(visibility!=VISIBLE) close(); else if(preview.isAvailable()) open(preview.getSurfaceTexture());
    }

    @SuppressLint("MissingPermission") // The page asks for it before it shows this view.
    private void open(SurfaceTexture surface) {
        if(thread!=null || done) return;
        HandlerThread worker=new HandlerThread("XSIME-camera"); worker.start(); thread=worker; camera=new Handler(worker.getLooper());
        CameraManager manager=getContext().getSystemService(CameraManager.class);
        try {
            String id=back(manager); if(id==null) throw new IllegalStateException();
            CameraCharacteristics about=manager.getCameraCharacteristics(id); size=size(about); surface.setDefaultBufferSize(size.getWidth(),size.getHeight()); fit();
            ImageReader reader=ImageReader.newInstance(size.getWidth(),size.getHeight(),ImageFormat.YUV_420_888,2); images=reader; reader.setOnImageAvailableListener(this::look,camera);
            Surface shown=new Surface(surface);
            manager.openCamera(id,new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice opened) {
                    if(thread!=worker) { opened.close(); return; }
                    device=opened;
                    try {
                        CaptureRequest.Builder request=opened.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW); request.addTarget(shown); request.addTarget(reader.getSurface());
                        int[] focus=about.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES);
                        if(focus!=null) for(int mode:focus) if(mode==CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE) request.set(CaptureRequest.CONTROL_AF_MODE,mode);
                        opened.createCaptureSession(Arrays.asList(shown,reader.getSurface()),new CameraCaptureSession.StateCallback() {
                            @Override public void onConfigured(CameraCaptureSession session) { try { if(thread==worker) session.setRepeatingRequest(request.build(),null,null); } catch(CameraAccessException | IllegalStateException lost) { fail(worker); } }
                            @Override public void onConfigureFailed(CameraCaptureSession session) { fail(worker); }
                        },camera);
                    } catch(CameraAccessException | IllegalStateException | IllegalArgumentException lost) { fail(worker); }
                }
                @Override public void onDisconnected(CameraDevice gone) { gone.close(); fail(worker); }
                @Override public void onError(CameraDevice broken,int error) { broken.close(); fail(worker); }
                @Override public void onClosed(CameraDevice closed) { shown.release(); reader.close(); worker.quitSafely(); }
            },camera);
        } catch(CameraAccessException | RuntimeException refused) { fail(worker); }
    }
    private void fail(HandlerThread worker) { main.post(() -> { if(thread==worker) { close(); done=true; unavailable.run(); } }); }
    private void close() {
        HandlerThread worker=thread; if(worker==null) return;
        Handler handler=camera; thread=null; camera=null; ImageReader reader=images; images=null;
        // After whatever is being opened, so that nothing is left on.
        handler.post(() -> { CameraDevice open=device; device=null; if(reader!=null) reader.setOnImageAvailableListener(null,null); if(open!=null) open.close(); else { if(reader!=null) reader.close(); worker.quitSafely(); } });
    }
    private static String back(CameraManager manager) throws CameraAccessException {
        String any=null;
        for(String id:manager.getCameraIdList()) { Integer facing=manager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING); if(facing!=null && facing==CameraCharacteristics.LENS_FACING_BACK) return id; if(any==null) any=id; }
        return any;
    }
    private static Size size(CameraCharacteristics about) {
        StreamConfigurationMap map=about.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP); Size[] sizes=map==null?null:map.getOutputSizes(ImageFormat.YUV_420_888); if(sizes==null || sizes.length==0) throw new IllegalStateException();
        Size best=null;
        for(Size size:sizes) if(size.getWidth()<=WIDTH && size.getHeight()<=HEIGHT && (best==null || (long)size.getWidth()*size.getHeight()>(long)best.getWidth()*best.getHeight())) best=size;
        return best==null?sizes[sizes.length-1]:best;
    }
    /** Fills the view without stretching the picture, whichever way the phone is held. */
    private void fit() {
        int width=preview.getWidth(),height=preview.getHeight(); if(size==null || width==0 || height==0 || preview.getDisplay()==null) return;
        int rotation=preview.getDisplay().getRotation(); float x=width/2f,y=height/2f,longer=Math.max(size.getWidth(),size.getHeight()),shorter=Math.min(size.getWidth(),size.getHeight()); Matrix matrix=new Matrix();
        if(rotation==Surface.ROTATION_90 || rotation==Surface.ROTATION_270) {
            RectF view=new RectF(0,0,width,height),picture=new RectF(x-shorter/2,y-longer/2,x+shorter/2,y+longer/2); matrix.setRectToRect(view,picture,Matrix.ScaleToFit.FILL);
            float scale=Math.max(height/shorter,width/longer); matrix.postScale(scale,scale,x,y); matrix.postRotate(90*(rotation-2),x,y);
        } else {
            float scale=Math.max(width/shorter,height/longer); matrix.setScale(shorter*scale/width,longer*scale/height,x,y); if(rotation==Surface.ROTATION_180) matrix.postRotate(180,x,y);
        }
        preview.setTransform(matrix);
    }
    private void look(ImageReader reader) {
        String code=null;
        try(Image image=reader.acquireLatestImage()) {
            if(image==null || done) return;
            Image.Plane light=image.getPlanes()[0]; ByteBuffer buffer=light.getBuffer(); int stride=light.getRowStride(); byte[] bytes=new byte[stride*image.getHeight()]; buffer.get(bytes,0,Math.min(bytes.length,buffer.remaining()));
            code=codes.read(bytes,stride,image.getWidth(),image.getHeight());
        } catch(IllegalStateException closed) { return; }
        if(code==null) return;
        String read=code; main.post(() -> { if(done) return; done=true; close(); found.accept(read); });
    }
}
