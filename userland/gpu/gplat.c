/* gplat: per-request GPU completion latency via EGL/GBM: clear + glFinish, N times */
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <fcntl.h>
#include <stdio.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){ int fd=open("/dev/dri/renderD128",O_RDWR); struct gbm_device*g=gbm_create_device(fd);
 PFNEGLGETPLATFORMDISPLAYEXTPROC gp=(void*)eglGetProcAddress("eglGetPlatformDisplayEXT"); EGLDisplay d=gp(EGL_PLATFORM_GBM_KHR,g,NULL);
 eglInitialize(d,0,0); eglBindAPI(EGL_OPENGL_API); EGLContext c=eglCreateContext(d,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,NULL); eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,c);
 printf("renderer=%s\n",glGetString(GL_RENDERER));
 GLuint fbo,tex; glGenFramebuffers(1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo); glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
 glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1024,1024,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
 double mx=0,sum=0; int N=40; for(int i=0;i<N;i++){ double t0=now(); glClearColor(i/40.f,0,0,1); glClear(GL_COLOR_BUFFER_BIT); glFinish(); double dt=now()-t0; sum+=dt; if(dt>mx)mx=dt; }
 printf("%d x (clear+glFinish): avg %.2f ms, max %.2f ms\n",N,sum/N*1e3,mx*1e3);
 unsigned char px[4]; double t0=now(); glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px); printf("readpixels %.2f ms -> %u\n",(now()-t0)*1e3,px[0]);
 return 0;}
