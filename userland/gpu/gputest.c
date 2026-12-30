/* gputest: offscreen EGL on GBM render node -> init Mesa driver, clear via GPU, read back, time N frames */
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(int argc,char**argv){
  const char *node = argc>1? argv[1] : "/dev/dri/renderD128";
  int fd=open(node,O_RDWR); if(fd<0){perror(node);return 1;}
  struct gbm_device *gbm=gbm_create_device(fd); if(!gbm){fprintf(stderr,"gbm_create_device failed\n");return 1;}
  PFNEGLGETPLATFORMDISPLAYEXTPROC getdpy=(void*)eglGetProcAddress("eglGetPlatformDisplayEXT");
  EGLDisplay dpy = getdpy? getdpy(EGL_PLATFORM_GBM_KHR, gbm, NULL) : eglGetDisplay((EGLNativeDisplayType)gbm);
  if(dpy==EGL_NO_DISPLAY){fprintf(stderr,"no display\n");return 1;}
  EGLint maj,min; if(!eglInitialize(dpy,&maj,&min)){fprintf(stderr,"eglInitialize failed %#x\n",eglGetError());return 1;}
  printf("EGL %d.%d vendor=%s\n",maj,min,eglQueryString(dpy,EGL_VENDOR));
  eglBindAPI(EGL_OPENGL_API);
  EGLint cfga[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
  EGLConfig cfg; EGLint n; if(!eglChooseConfig(dpy,cfga,&cfg,1,&n)||n<1){ /* surfaceless fallback */ n=0; }
  EGLContext ctx=eglCreateContext(dpy,n?cfg:EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,NULL);
  if(ctx==EGL_NO_CONTEXT){fprintf(stderr,"eglCreateContext failed %#x\n",eglGetError());return 1;}
  EGLSurface surf=EGL_NO_SURFACE;
  if(n){ EGLint pa[]={EGL_WIDTH,256,EGL_HEIGHT,256,EGL_NONE}; surf=eglCreatePbufferSurface(dpy,cfg,pa); }
  if(!eglMakeCurrent(dpy,surf,surf,ctx)){fprintf(stderr,"eglMakeCurrent failed %#x\n",eglGetError());return 1;}
  printf("GL_VENDOR=%s\nGL_RENDERER=%s\nGL_VERSION=%s\n",glGetString(GL_VENDOR),glGetString(GL_RENDERER),glGetString(GL_VERSION));
  /* GPU work: FBO clear + readback */
  GLuint fbo,tex; glGenFramebuffers(&fbo? 1:1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo);
  glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex); glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,512,512,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
  glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
  printf("FBO status=%#x (0x8cd5 = complete)\n",glCheckFramebufferStatus(GL_FRAMEBUFFER));
  glViewport(0,0,512,512); glClearColor(0.25f,0.5f,0.75f,1.0f); glClear(GL_COLOR_BUFFER_BIT);
  unsigned char px[4]={0}; glReadPixels(10,10,1,1,GL_RGBA,GL_UNSIGNED_BYTE,px);
  printf("readback pixel = %u %u %u %u (expect ~64 128 191 255)\n",px[0],px[1],px[2],px[3]);
  /* throughput: 300 clears w/ varying colour + finish */
  double t0=now(); for(int i=0;i<300;i++){ glClearColor((i&255)/255.f,0,0,1); glClear(GL_COLOR_BUFFER_BIT); } glFinish(); double dt=now()-t0;
  printf("300 x 512^2 clears: %.1f ms (%.0f fps-equivalent)  glGetError=%#x\n",dt*1e3,300/dt,glGetError());
  return 0; }
