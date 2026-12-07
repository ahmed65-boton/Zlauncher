package zlauncher.agent;

import java.io.*;
import java.lang.instrument.*;
import java.security.ProtectionDomain;

/** Keeps the LWJGL 2 window non-resizable. No threads or external libraries. */
public final class WindowLock {
    public static void premain(String ignored, Instrumentation inst) {
        inst.addTransformer(new ClassFileTransformer() {
            public byte[] transform(ClassLoader loader, String name, Class<?> cls,
                    ProtectionDomain pd, byte[] bytes) {
                if (!"org/lwjgl/opengl/Display".equals(name)) return null;
                try { return patch(bytes); }
                catch (IOException | RuntimeException ex) {
                    System.err.println("Zlauncher window lock failed: " + ex);
                    return null;
                }
            }
        });
    }
    private static int u2(byte[] a,int p){return ((a[p]&255)<<8)|(a[p+1]&255);}
    private static int u4(byte[] a,int p){return (u2(a,p)<<16)|u2(a,p+2);}
    private static int skipMember(byte[] a,int p){int n=u2(a,p+6);p+=8;while(n-->0)p+=6+u4(a,p+2);return p;}
    static byte[] patch(byte[] a) throws IOException {
        if(u4(a,0)!=0xcafebabe) throw new IOException("Not a class");
        int count=u2(a,8),p=10; String[] utf=new String[count];
        for(int i=1;i<count;i++) {
            int tag=a[p++]&255;
            switch(tag){
                case 1: int len=u2(a,p); utf[i]=new String(a,p+2,len,"UTF-8");p+=2+len;break;
                case 3:case 4:case 9:case 10:case 11:case 12:case 17:case 18:p+=4;break;
                case 5:case 6:p+=8;i++;break;
                case 7:case 8:case 16:case 19:case 20:p+=2;break;
                case 15:p+=3;break;
                default:throw new IOException("Unknown constant pool tag: "+tag);
            }
        }
        p+=6;int interfaces=u2(a,p);p+=2+interfaces*2;
        int fields=u2(a,p);p+=2;while(fields-->0)p=skipMember(a,p);
        int methods=u2(a,p);p+=2;
        while(methods-->0){
            boolean match="setResizable".equals(utf[u2(a,p+2)])&&"(Z)V".equals(utf[u2(a,p+4)])&&(u2(a,p)&8)!=0;
            int attrs=u2(a,p+6);p+=8;
            while(attrs-->0){
                int length=u4(a,p+2);
                if(match&&"Code".equals(utf[u2(a,p)])){
                    ByteArrayOutputStream buf=new ByteArrayOutputStream(a.length);
                    DataOutputStream out=new DataOutputStream(buf);
                    out.write(a,0,p+2);out.writeInt(13);
                    out.writeShort(0);out.writeShort(1);out.writeInt(1);out.writeByte(0xb1);
                    out.writeShort(0);out.writeShort(0);
                    out.write(a,p+6+length,a.length-p-6-length);
                    return buf.toByteArray();
                }
                p+=6+length;
            }
        }
        throw new IOException("LWJGL setResizable not found");
    }
}
