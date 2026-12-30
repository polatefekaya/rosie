/* Universal X11 MIT-SHM Screen Capture implementation (runtime `dlopen` — zero link bloat). */
#define _POSIX_C_SOURCE 200809L
#include "cu/capture_x11.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>

/* Minimal ABI-stable Xlib / XShm declarations (matches standard X11R6 / libX11.so.6 ABI on Linux). */
typedef struct _XDisplay Display;
typedef unsigned long Window;
typedef unsigned long Drawable;
typedef unsigned long VisualID;
typedef int Bool;

typedef struct {
    int width, height;
    int xoffset;
    int format;
    char *data;
    int byte_order;
    int bitmap_unit;
    int bitmap_bit_order;
    int bitmap_pad;
    int depth;
    int bytes_per_line;
    int bits_per_pixel;
    unsigned long red_mask;
    unsigned long green_mask;
    unsigned long blue_mask;
    void *obdata;
    struct {
        void *create_image;
        int (*destroy_image)(void *);
        unsigned long (*get_pixel)(void *, int, int);
        int (*put_pixel)(void *, int, int, unsigned long);
        void *sub_image;
        int (*add_pixel)(void *, long);
    } f;
} XImageCompat;

typedef struct {
    unsigned long shmseg;
    int           shmid;
    char         *shmaddr;
    Bool          readOnly;
} XShmSegmentInfoCompat;

typedef struct {
    int x, y;
    int width, height;
    int border_width;
    int depth;
    void *visual;
    Window root;
    int c_class;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    Bool save_under;
    unsigned long colormap;
    Bool map_installed;
    int map_state;
    long all_event_masks;
    long your_event_mask;
    long do_not_propagate_mask;
    Bool override_redirect;
    void *screen;
} XWindowAttributesCompat;

typedef Display *(*FnXOpenDisplay)(const char *);
typedef int      (*FnXCloseDisplay)(Display *);
typedef int      (*FnXDefaultScreen)(Display *);
typedef Window   (*FnXRootWindow)(Display *, int);
typedef int      (*FnXGetWindowAttributes)(Display *, Window, XWindowAttributesCompat *);
typedef XImageCompat *(*FnXGetImage)(Display *, Drawable, int, int, unsigned int, unsigned int, unsigned long, int);
typedef Bool     (*FnXQueryPointer)(Display *, Window, Window *, Window *, int *, int *, int *, int *, unsigned int *);
typedef Bool     (*FnXShmQueryExtension)(Display *);
typedef XImageCompat *(*FnXShmCreateImage)(Display *, void *, unsigned int, int, char *, XShmSegmentInfoCompat *, unsigned int, unsigned int);
typedef Bool     (*FnXShmAttach)(Display *, XShmSegmentInfoCompat *);
typedef Bool     (*FnXShmDetach)(Display *, XShmSegmentInfoCompat *);
typedef Bool     (*FnXShmGetImage)(Display *, Drawable, XImageCompat *, int, int, unsigned long);

struct RosieX11Capture {
    void                  *lib_x11;
    void                  *lib_xext;
    Display               *dpy;
    Window                 root;

    FnXCloseDisplay        pXCloseDisplay;
    FnXGetWindowAttributes pXGetWindowAttributes;
    FnXGetImage            pXGetImage;
    FnXQueryPointer        pXQueryPointer;
    FnXShmCreateImage      pXShmCreateImage;
    FnXShmAttach           pXShmAttach;
    FnXShmDetach           pXShmDetach;
    FnXShmGetImage         pXShmGetImage;

    bool                   has_shm;
    bool                   shm_attached;
    XImageCompat          *shm_img;
    XShmSegmentInfoCompat  shm_info;
    int32_t                shm_w;
    int32_t                shm_h;
};

static void x11_release_shm(RosieX11Capture *c) {
    if (!c) return;
    if (c->shm_attached && c->dpy && c->pXShmDetach) {
        c->pXShmDetach(c->dpy, &c->shm_info);
        c->shm_attached = false;
    }
    if (c->shm_img && c->shm_img->f.destroy_image) {
        c->shm_img->f.destroy_image(c->shm_img);
        c->shm_img = NULL;
    }
    if (c->shm_info.shmaddr && c->shm_info.shmaddr != (char *)-1) {
        shmdt(c->shm_info.shmaddr);
        c->shm_info.shmaddr = NULL;
    }
    c->shm_w = 0;
    c->shm_h = 0;
}

bool rosie_x11_capture_available(void) {
    const char *disp = getenv("DISPLAY");
    if (!disp || !*disp) return false;
    void *h = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!h) return false;
    dlclose(h);
    return true;
}

RosieX11Capture *rosie_x11_capture_create(void) {
    const char *disp = getenv("DISPLAY");
    if (!disp || !*disp) return NULL;

    void *lx11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!lx11) return NULL;

    FnXOpenDisplay pOpen = NULL;
    FnXDefaultScreen pDefScr = NULL;
    FnXRootWindow pRoot = NULL;
    *(void **)&pOpen   = dlsym(lx11, "XOpenDisplay");
    *(void **)&pDefScr = dlsym(lx11, "XDefaultScreen");
    *(void **)&pRoot   = dlsym(lx11, "XRootWindow");
    if (!pOpen || !pDefScr || !pRoot) {
        dlclose(lx11);
        return NULL;
    }

    Display *dpy = pOpen(disp);
    if (!dpy) {
        dlclose(lx11);
        return NULL;
    }

    RosieX11Capture *c = (RosieX11Capture *)calloc(1u, sizeof(*c));
    if (!c) {
        FnXCloseDisplay pClose = NULL;
        *(void **)&pClose = dlsym(lx11, "XCloseDisplay");
        if (pClose) pClose(dpy);
        dlclose(lx11);
        return NULL;
    }
    c->lib_x11 = lx11;
    c->dpy     = dpy;
    c->root    = pRoot(dpy, pDefScr(dpy));
    *(void **)&c->pXCloseDisplay        = dlsym(lx11, "XCloseDisplay");
    *(void **)&c->pXGetWindowAttributes = dlsym(lx11, "XGetWindowAttributes");
    *(void **)&c->pXGetImage            = dlsym(lx11, "XGetImage");
    *(void **)&c->pXQueryPointer        = dlsym(lx11, "XQueryPointer");

    c->lib_xext = dlopen("libXext.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (c->lib_xext) {
        FnXShmQueryExtension pQuery = NULL;
        *(void **)&pQuery              = dlsym(c->lib_xext, "XShmQueryExtension");
        *(void **)&c->pXShmCreateImage = dlsym(c->lib_xext, "XShmCreateImage");
        *(void **)&c->pXShmAttach      = dlsym(c->lib_xext, "XShmAttach");
        *(void **)&c->pXShmDetach      = dlsym(c->lib_xext, "XShmDetach");
        *(void **)&c->pXShmGetImage    = dlsym(c->lib_xext, "XShmGetImage");
        if (pQuery && c->pXShmCreateImage && c->pXShmAttach && c->pXShmDetach && c->pXShmGetImage) {
            c->has_shm = (pQuery(dpy) != 0);
        }
    }
    return c;
}

static void convert_ximage_to_rgba(const XImageCompat *img, uint8_t *rgba, int32_t w, int32_t h) {
    /* Standard 24/32-bpp little-endian X11 images are BGRX (red_mask = 0x00FF0000). */
    bool fast_bgrx = (img->bits_per_pixel == 32 && img->red_mask == 0x00FF0000UL &&
                      img->green_mask == 0x0000FF00UL && img->blue_mask == 0x000000FFUL);
    size_t dst_stride = (size_t)w * 4u;
    if (fast_bgrx) {
        for (int32_t y = 0; y < h; y++) {
            const uint8_t *s = (const uint8_t *)img->data + (size_t)y * (size_t)img->bytes_per_line;
            uint8_t       *d = rgba + (size_t)y * dst_stride;
            for (int32_t x = 0; x < w; x++) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255u;
                s += 4;
                d += 4;
            }
        }
        return;
    }
    for (int32_t y = 0; y < h; y++) {
        uint8_t *d = rgba + (size_t)y * dst_stride;
        for (int32_t x = 0; x < w; x++) {
            unsigned long px = img->f.get_pixel ? img->f.get_pixel((void *)img, x, y) : 0UL;
            d[0] = (uint8_t)((px & img->red_mask) >> 16);
            d[1] = (uint8_t)((px & img->green_mask) >> 8);
            d[2] = (uint8_t)(px & img->blue_mask);
            d[3] = 255u;
            d += 4;
        }
    }
}

bool rosie_x11_capture_grab(RosieX11Capture *c,
                            uint8_t        **rgba_out,
                            int32_t         *w_out,
                            int32_t         *h_out,
                            int32_t         *stride_out,
                            bool            *has_cursor_out,
                            int32_t         *cursor_x_out,
                            int32_t         *cursor_y_out) {
    if (!c || !c->dpy || !c->pXGetWindowAttributes || !rgba_out || !w_out || !h_out || !stride_out) {
        return false;
    }
    XWindowAttributesCompat attr;
    memset(&attr, 0, sizeof(attr));
    if (!c->pXGetWindowAttributes(c->dpy, c->root, &attr) || attr.width <= 0 || attr.height <= 0) {
        return false;
    }
    int32_t w = attr.width;
    int32_t h = attr.height;

    XImageCompat *img = NULL;
    bool owned_img = false;

    if (c->has_shm) {
        if (!c->shm_attached || c->shm_w != w || c->shm_h != h) {
            x11_release_shm(c);
            c->shm_img = c->pXShmCreateImage(c->dpy, attr.visual, (unsigned int)attr.depth,
                                             2 /* ZPixmap */, NULL, &c->shm_info,
                                             (unsigned int)w, (unsigned int)h);
            if (c->shm_img) {
                size_t seg_sz = (size_t)c->shm_img->bytes_per_line * (size_t)c->shm_img->height;
                c->shm_info.shmid = shmget(IPC_PRIVATE, seg_sz, IPC_CREAT | 0600);
                if (c->shm_info.shmid >= 0) {
                    c->shm_info.shmaddr = (char *)shmat(c->shm_info.shmid, NULL, 0);
                    /* Mark segment auto-remove on detach so even a crash never leaks SysV SHM! */
                    (void)shmctl(c->shm_info.shmid, IPC_RMID, NULL);
                    if (c->shm_info.shmaddr != (char *)-1) {
                        c->shm_img->data     = c->shm_info.shmaddr;
                        c->shm_info.readOnly = 0;
                        if (c->pXShmAttach(c->dpy, &c->shm_info)) {
                            c->shm_attached = true;
                            c->shm_w = w;
                            c->shm_h = h;
                        }
                    }
                }
            }
            if (!c->shm_attached) {
                x11_release_shm(c);
                c->has_shm = false;
            }
        }
        if (c->shm_attached && c->pXShmGetImage(c->dpy, c->root, c->shm_img, 0, 0, ~0UL)) {
            img = c->shm_img;
        }
    }

    if (!img && c->pXGetImage) {
        img = c->pXGetImage(c->dpy, c->root, 0, 0, (unsigned int)w, (unsigned int)h, ~0UL, 2 /* ZPixmap */);
        owned_img = (img != NULL);
    }
    if (!img) return false;

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!rgba) {
        if (owned_img && img->f.destroy_image) img->f.destroy_image(img);
        return false;
    }
    convert_ximage_to_rgba(img, rgba, w, h);
    if (owned_img && img->f.destroy_image) img->f.destroy_image(img);

    *rgba_out   = rgba;
    *w_out      = w;
    *h_out      = h;
    *stride_out = w * 4;

    if (has_cursor_out && cursor_x_out && cursor_y_out && c->pXQueryPointer) {
        Window rw = 0, cw = 0;
        int rx = 0, ry = 0, wx = 0, wy = 0;
        unsigned int mask = 0u;
        if (c->pXQueryPointer(c->dpy, c->root, &rw, &cw, &rx, &ry, &wx, &wy, &mask)) {
            *has_cursor_out = true;
            *cursor_x_out   = rx;
            *cursor_y_out   = ry;
        }
    }
    return true;
}

void rosie_x11_capture_destroy(RosieX11Capture *c) {
    if (!c) return;
    x11_release_shm(c);
    if (c->dpy && c->pXCloseDisplay) c->pXCloseDisplay(c->dpy);
    if (c->lib_xext) dlclose(c->lib_xext);
    if (c->lib_x11)  dlclose(c->lib_x11);
    free(c);
}
