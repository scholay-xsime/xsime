package org.scholay.rimes.core;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.zip.CRC32;

/** Splits an animated PNG into ordinary PNG images. Only the plain "replace this area" kind that ships with the app is read. */
public final class Apng {
    private static final byte[] SIGNATURE={(byte)137,'P','N','G',13,10,26,10};
    public static final class Frame {
        public final byte[] png; public final int x,y,millis;
        Frame(byte[] png,int x,int y,int millis) { this.png=png; this.x=x; this.y=y; this.millis=millis; }
    }
    public final int width,height; public final List<Frame> frames;
    private Apng(int width,int height,List<Frame> frames) { this.width=width; this.height=height; this.frames=frames; }
    public static Apng read(byte[] data) {
        if(data.length<8 || !Arrays.equals(Arrays.copyOf(data,8),SIGNATURE)) throw new IllegalArgumentException("Not a PNG");
        ByteBuffer in=ByteBuffer.wrap(data); in.position(8); byte[] header=null,control=null; ByteArrayOutputStream image=new ByteArrayOutputStream(); List<Frame> frames=new ArrayList<>();
        while(in.remaining()>=12) {
            int length=in.getInt(); byte[] kind=new byte[4]; in.get(kind); String type=new String(kind,StandardCharsets.US_ASCII); if(length<0 || length>in.remaining()-4) throw new IllegalArgumentException("Damaged PNG");
            byte[] body=new byte[length]; in.get(body); in.getInt();
            if(type.equals("IHDR") && length==13) header=body;
            else if(type.equals("fcTL") && length==26) { if(control!=null) frames.add(frame(header,control,image.toByteArray())); control=body; image.reset(); }
            else if(type.equals("IDAT") && control!=null) image.write(body,0,length);
            else if(type.equals("fdAT") && control!=null && length>4) image.write(body,4,length-4);
        }
        if(header==null || control==null) throw new IllegalArgumentException("Not an animated PNG");
        frames.add(frame(header,control,image.toByteArray())); ByteBuffer size=ByteBuffer.wrap(header); return new Apng(size.getInt(0),size.getInt(4),frames);
    }
    private static Frame frame(byte[] header,byte[] control,byte[] image) {
        ByteBuffer value=ByteBuffer.wrap(control); if(header==null || image.length==0 || control[24]!=0 || control[25]!=0) throw new IllegalArgumentException("Unsupported animation");
        int divisor=value.getShort(22)&0xffff,millis=Math.max(20,(value.getShort(20)&0xffff)*1000/(divisor==0?100:divisor)); byte[] own=header.clone(); System.arraycopy(control,4,own,0,8);
        ByteArrayOutputStream out=new ByteArrayOutputStream(); out.write(SIGNATURE,0,8); chunk(out,"IHDR",own); chunk(out,"IDAT",image); chunk(out,"IEND",new byte[0]); return new Frame(out.toByteArray(),value.getInt(12),value.getInt(16),millis);
    }
    private static void chunk(ByteArrayOutputStream out,String type,byte[] body) {
        byte[] kind=type.getBytes(StandardCharsets.US_ASCII); CRC32 crc=new CRC32(); crc.update(kind); crc.update(body);
        ByteBuffer value=ByteBuffer.allocate(body.length+12).putInt(body.length).put(kind).put(body).putInt((int)crc.getValue()); out.write(value.array(),0,value.capacity());
    }
}
