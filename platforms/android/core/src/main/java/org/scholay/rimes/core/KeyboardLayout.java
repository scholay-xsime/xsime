package org.scholay.rimes.core;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/** iOS cap geometry with separate, contiguous touch cells. Dimensions are in dp. */
public final class KeyboardLayout {
    public enum Mode { QWERTY, NINE_KEY, NUMERIC, SYMBOLS, EMOJI }
    public enum Action { TEXT, SHIFT, DELETE, RETURN, NUMBERS, SYMBOLS, LANGUAGE, EMOJI, SPACE, RESET, PUNCTUATION, BUFFER }
    public static final String[] EMOJIS={"😀","😄","😂","🥹","😊","😍","😘","😎","🤔","😅",
            "😭","🥰","👍","🙏","❤️","🎉","🔥","✨","🌹","💪","👌","🤝","👏","💯","☀️","🌙","🍀","☕","🐱","🐶"};
    public static final class Key {
        public final Action action;
        public final String text;
        public final float x,y,width,height;
        public final float visualX,visualY,visualWidth,visualHeight;
        Key(Action action,String text,float x,float y,float width,float height,
                float visualX,float visualY,float visualWidth,float visualHeight) {
            this.action=action; this.text=text; this.x=x; this.y=y; this.width=width; this.height=height;
            this.visualX=visualX; this.visualY=visualY; this.visualWidth=visualWidth; this.visualHeight=visualHeight;
        }
    }
    /** Nine-key columns relative to one letter column: the side columns, and 123 and 中/英 beside Space. */
    private static final float NINE_SIDE=0.85f,NINE_BOTTOM=0.6f;
    /** Marks shown at once in the nine-key list of marks. */
    public static final int VISIBLE_MARKS=4;
    private KeyboardLayout() {}
    public static int height(boolean landscape) { return landscape?143:206; }
    public static List<Key> keys(float width,boolean landscape,Mode mode) { return keys(width,landscape,mode,false); }
    /** Chinese input swaps the number and symbol rows for the marks they type; other modes ignore it. */
    public static List<Key> keys(float width,boolean landscape,Mode mode,boolean chinese) {
        return keys(width,landscape,mode,chinese,false,true);
    }
    public static List<Key> keys(float width,boolean landscape,Mode mode,boolean chinese,boolean numericGrid,boolean wideSpace) {
        if(width<=0) throw new IllegalArgumentException("Keyboard width must be positive");
        List<Key> result=new ArrayList<>(); float row=height(landscape)/4f;
        float gap=landscape?5:6,rowGap=landscape?5:10,capHeight=(height(landscape)-3*rowGap)/4f;
        if(mode==Mode.NUMERIC && numericGrid) {
            float unit=width/4,capUnit=(width-3*gap)/4;
            for(int digit=1;digit<=9;digit++) nine(result,Action.TEXT,String.valueOf(digit),(digit-1)%3,(digit-1)/3,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.TEXT,"0",1,3,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.TEXT,".",2,3,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.NUMBERS,"",0,3,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.DELETE,"",3,0,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.SYMBOLS,"",3,1,1,1,unit,row,capUnit,capHeight,gap,rowGap);
            nine(result,Action.RETURN,"",3,2,1,2,unit,row,capUnit,capHeight,gap,rowGap);
        } else if(mode==Mode.NINE_KEY) {
            // Proportions of the iPhone's NineKeyProportions (StandardKeyboardGeometry.swift):
            // marks | 1 2 3 | delete
            // marks | 4 5 6 | clear
            // marks | 7 8 9 | return
            // symbols | 123  space  language | return
            float unit=(width-4*gap)/(3+2*NINE_SIDE),side=unit*NINE_SIDE,center=side+gap,right=width-side;
            float bottom=unit*NINE_BOTTOM,span=3*unit+2*gap;
            cell(result,Action.PUNCTUATION,"",0,0,side,3,width,row,capHeight,gap,rowGap);
            cell(result,Action.SYMBOLS,"",0,3,side,1,width,row,capHeight,gap,rowGap);
            cell(result,Action.DELETE,"",right,0,side,1,width,row,capHeight,gap,rowGap);
            cell(result,Action.RESET,"",right,1,side,1,width,row,capHeight,gap,rowGap);
            cell(result,Action.RETURN,"",right,2,side,2,width,row,capHeight,gap,rowGap);
            cell(result,Action.NUMBERS,"",center,3,bottom,1,width,row,capHeight,gap,rowGap);
            cell(result,Action.SPACE,"",center+bottom+gap,3,span-2*(bottom+gap),1,width,row,capHeight,gap,rowGap);
            cell(result,Action.LANGUAGE,"",center+span-bottom,3,bottom,1,width,row,capHeight,gap,rowGap);
            for(int digit=1;digit<=9;digit++) cell(result,Action.TEXT,String.valueOf(digit),
                    center+(digit-1)%3*(unit+gap),(digit-1)/3,unit,1,width,row,capHeight,gap,rowGap);
        } else {
            float unit=width/10,capUnit=(width-9*gap)/10;
            if(mode==Mode.EMOJI) {
                for(int i=0;i<EMOJIS.length;i++) letter(result,EMOJIS[i],i%10,i/10,unit,row,capUnit,capHeight,gap,rowGap);
            } else {
                String[] rows=mode==Mode.QWERTY?new String[]{"qwertyuiop","asdfghjkl","zxcvbnm"}
                        :PunctuationLayout.rows(mode==Mode.SYMBOLS,chinese);
                for(int r=0;r<3;r++) {
                    String letters=rows[r]; float start=(10-letters.length())/2f;
                    for(int i=0;i<letters.length();i++) letter(result,letters.substring(i,i+1),start+i,r,unit,row,capUnit,capHeight,gap,rowGap);
                }
                float sideWidth=Math.max(capUnit,width*0.115f);
                add(result,mode==Mode.QWERTY?Action.SHIFT:Action.SYMBOLS,"",0,2*row,1.3f*unit,row,
                        0,2*(capHeight+rowGap),sideWidth,capHeight);
                float deleteWidth=Math.max(sideWidth,width*0.14f);
                add(result,Action.DELETE,"",8.5f*unit,2*row,1.5f*unit,row,
                        width-deleteWidth,2*(capHeight+rowGap),deleteWidth,capHeight);
            }
            Action[] footer=mode==Mode.EMOJI
                    ?new Action[]{Action.NUMBERS,Action.EMOJI,Action.LANGUAGE,Action.SPACE,Action.DELETE}
                    :mode==Mode.QWERTY && !wideSpace?new Action[]{Action.NUMBERS,Action.EMOJI,Action.PUNCTUATION,Action.SPACE,Action.PUNCTUATION,Action.LANGUAGE,Action.RETURN}
                    :new Action[]{Action.NUMBERS,Action.LANGUAGE,Action.SPACE,Action.RETURN};
            float[] weights=mode==Mode.QWERTY && !wideSpace?new float[]{1.2f,1,1,3.6f,1,1,1.2f}
                    :mode==Mode.EMOJI?new float[]{1,1,1,4.8f,2.2f}:new float[]{1,1,5.8f,2.2f};
            float x=0,footerUnit=(width-(footer.length-1)*gap)/10;
            for(int i=0;i<footer.length;i++) {
                float w=footerUnit*weights[i];
                float left=i==0?0:x-gap/2,right=i==footer.length-1?width:x+w+gap/2;
                String text=footer[i]==Action.PUNCTUATION?(i==2?",":"."):"";
                add(result,footer[i],text,left,3*row,right-left,row,x,3*(capHeight+rowGap),w,capHeight);
                x+=w+gap;
            }
        }
        return Collections.unmodifiableList(result);
    }
    private static void letter(List<Key> keys,String text,float column,int r,float unit,float row,
            float capUnit,float capHeight,float gap,float rowGap) {
        add(keys,Action.TEXT,text,column*unit,r*row,unit,row,
                column*(capUnit+gap),r*(capHeight+rowGap),capUnit,capHeight);
    }
    /** A cap of any width; its touch cell reaches half-way to the neighbours and to the keyboard's edges. */
    private static void cell(List<Key> keys,Action action,String text,float capX,int r,float capWidth,int rows,
            float width,float row,float capHeight,float gap,float rowGap) {
        float left=capX<=0.01f?0:capX-gap/2,right=capX+capWidth>=width-0.01f?width:capX+capWidth+gap/2;
        add(keys,action,text,left,r*row,right-left,rows*row,capX,r*(capHeight+rowGap),capWidth,rows*capHeight+(rows-1)*rowGap);
    }
    private static void nine(List<Key> keys,Action action,String text,int c,int r,int columns,int rows,
            float unit,float row,float capUnit,float capHeight,float gap,float rowGap) {
        add(keys,action,text,c*unit,r*row,columns*unit,rows*row,
                c*(capUnit+gap),r*(capHeight+rowGap),columns*capUnit+(columns-1)*gap,
                rows*capHeight+(rows-1)*rowGap);
    }
    private static void add(List<Key> keys,Action action,String text,float x,float y,float w,float h,
            float capX,float capY,float capW,float capH) {
        keys.add(new Key(action,text,x,y,w,h,capX,capY,capW,capH));
    }
}
