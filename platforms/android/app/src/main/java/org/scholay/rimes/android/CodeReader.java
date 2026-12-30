package org.scholay.rimes.android;

import com.google.zxing.BinaryBitmap;
import com.google.zxing.DecodeHintType;
import com.google.zxing.LuminanceSource;
import com.google.zxing.PlanarYUVLuminanceSource;
import com.google.zxing.ReaderException;
import com.google.zxing.common.GlobalHistogramBinarizer;
import com.google.zxing.common.HybridBinarizer;
import com.google.zxing.qrcode.QRCodeReader;
import java.util.Collections;
import java.util.Map;

/** Finds a QR code in one grey picture of the camera's. Nothing of the picture is kept. */
final class CodeReader {
    private static final Map<DecodeHintType,?> HINTS=Collections.singletonMap(DecodeHintType.TRY_HARDER,Boolean.TRUE);
    private final QRCodeReader reader=new QRCodeReader();
    private int turn;

    /** Null when there is none to be read. Not for the main thread. */
    String read(byte[] light,int stride,int width,int height) {
        LuminanceSource picture=new PlanarYUVLuminanceSource(light,stride,height,0,0,width,height,false);
        // A screen in a dark room and one in the sun need different ways of telling black from white, and a dark page shows the code light on dark.
        int way=turn++%4; if(way>=2) picture=picture.invert();
        try { return reader.decode(new BinaryBitmap(way%2==0?new HybridBinarizer(picture):new GlobalHistogramBinarizer(picture)),HINTS).getText(); }
        catch(ReaderException | RuntimeException none) { return null; } finally { reader.reset(); }
    }
}
