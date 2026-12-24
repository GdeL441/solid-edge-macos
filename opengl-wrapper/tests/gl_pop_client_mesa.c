/* Plain Linux program, Mesa only: no Wine, no wrapper, no second thread.
 * After glPopClientAttrib a draw from a buffer object must use that buffer. gcc -w gl_pop_client_mesa.c -l:libOSMesa.so.8 && ./a.out
 * Mesa 25.1.7 fails this: "popped, from the same buffer again" shows the program's memory. It is why gl_thread_test.c
 * leaves the memory of that step alone. */
/* the few OpenGL names used, so that no header is needed */
enum{GL_FLOAT=0x1406,GL_VERTEX_ARRAY=0x8074,GL_COLOR_BUFFER_BIT=0x4000,GL_TRIANGLES=4,GL_VERSION=0x1F02,GL_VERTEX_ARRAY_POINTER=0x808E};
extern void glFinish(void),glVertexPointer(int,unsigned,int,const void*),glEnableClientState(unsigned),glClear(unsigned),glDrawArrays(unsigned,int,int),glPushClientAttrib(unsigned),glPopClientAttrib(void),glGetIntegerv(unsigned,int*),glGetPointerv(unsigned,void**);
extern const unsigned char*glGetString(unsigned); extern unsigned glGetError(void);
#include <stdio.h>
#include <string.h>
extern void *OSMesaCreateContextExt(int,int,int,int,void*); extern int OSMesaMakeCurrent(void*,void*,int,int,int); extern void *OSMesaGetProcAddress(const char*);
static unsigned px[64*64]; static float buf[9]={-1,-1,0, 0,-1,0, -1,0,0}, mem[9]={0,0,0, 1,0,0, 1,1,0};
static void (*bind)(int,unsigned),(*gen)(int,unsigned*),(*data)(int,long,const void*,int); static unsigned vb,vb2;
static void where(const char*t){int i,l=0,r=0;glFinish();for(i=0;i<4096;i++)if(px[i]&0xffffff){if(i%64<32)l++;else r++;}printf("%-58s buffer's triangle %4d px, program memory's %4d px\n",t,l,r);}
static void frombuf(unsigned b){bind(0x8892,b);glVertexPointer(3,GL_FLOAT,0,0);glEnableClientState(GL_VERTEX_ARRAY);glClear(GL_COLOR_BUFFER_BIT);glDrawArrays(GL_TRIANGLES,0,3);}
int main(void){void*c=OSMesaCreateContextExt(0x1908,24,8,0,0);int same;OSMesaMakeCurrent(c,px,0x1401,64,64);bind=OSMesaGetProcAddress("glBindBuffer");gen=OSMesaGetProcAddress("glGenBuffers");data=OSMesaGetProcAddress("glBufferData");
 printf("%s\n",glGetString(GL_VERSION));gen(1,&vb);bind(0x8892,vb);data(0x8892,sizeof buf,buf,0x88e4);gen(1,&vb2);bind(0x8892,vb2);data(0x8892,sizeof buf,buf,0x88e4);
 for(same=1;same>=0;same--){
 frombuf(vb);where("from the buffer");
 glPushClientAttrib(~0u);bind(0x8892,0);glVertexPointer(3,GL_FLOAT,0,mem);glClear(GL_COLOR_BUFFER_BIT);glDrawArrays(GL_TRIANGLES,0,3);where("pushed, from the program's memory");glPopClientAttrib();
 frombuf(same?vb:vb2);where(same?"popped, from the same buffer again":"popped, from another buffer");
 {int b;void*p;glGetIntegerv(0x8896,&b);glGetPointerv(GL_VERTEX_ARRAY_POINTER,&p);printf("   Mesa itself reports: buffer %d, offset %ld\n",b,(long)p);}
 mem[0]=.9f;glClear(GL_COLOR_BUFFER_BIT);glDrawArrays(GL_TRIANGLES,0,3);where("same draw after the program changed its memory");mem[0]=0;}
 return glGetError();}
