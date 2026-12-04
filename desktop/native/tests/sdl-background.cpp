#include "streaming/video/ffmpeg-renderers/sdlvideobackground.h"
#include <QtTest>
#include <vector>

class SdlBackgroundTests final : public QObject {
    Q_OBJECT
    SDL_Surface* surface = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* texture = nullptr;
    void seed() {
        SDL_SetRenderDrawColor(renderer, 210, 40, 170, 255);
        QCOMPARE(SDL_RenderClear(renderer), 0);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    }
    quint32 pixel(int x, int y) {
        quint32 value = 0;const SDL_Rect rectangle{x,y,1,1};
        if (SDL_RenderReadPixels(renderer,&rectangle,SDL_PIXELFORMAT_ARGB8888,&value,4))qFatal("SDL readback failed");
        return value & 0xffffff;
    }
    void draw(const SDL_Rect& rectangle) {
        QCOMPARE(SDL_RenderSetViewport(renderer,&rectangle),0);
        QCOMPARE(SDL_RenderCopy(renderer,texture,nullptr,nullptr),0);
        QCOMPARE(SDL_RenderSetViewport(renderer,nullptr),0);
    }
private slots:
    void init() {
        surface=SDL_CreateRGBSurfaceWithFormat(0,64,48,32,SDL_PIXELFORMAT_ARGB8888);QVERIFY(surface);
        renderer=SDL_CreateSoftwareRenderer(surface);QVERIFY(renderer);
        texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,8,8);QVERIFY(texture);
        std::vector<quint32> pixels(64,0xff20c060);
        QCOMPARE(SDL_UpdateTexture(texture,nullptr,pixels.data(),8*4),0);
        QCOMPARE(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE),0);seed();
    }
    void cleanup() {SDL_DestroyTexture(texture);SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);}
    void opaqueFullCopyReplacesOldImageAndOverlayWithoutClear() {
        const SDL_Rect full{0,0,64,48};
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);
        QCOMPARE(pixel(0,0),quint32(0xd228aa)); // the redundant clear was skipped
        draw(full);
        SDL_SetRenderDrawColor(renderer,255,255,255,255);SDL_Rect overlay{8,8,12,12};
        QCOMPARE(SDL_RenderFillRect(renderer,&overlay),0);SDL_SetRenderDrawColor(renderer,0,0,0,255);
        QCOMPARE(pixel(10,10),quint32(0xffffff));
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);draw(full);
        for(int y=0;y<48;++y)for(int x=0;x<64;++x)QCOMPARE(pixel(x,y),quint32(0x20c060));
    }
    void changedAspectRatioClearsEveryExposedBorder() {
        for(const SDL_Rect video : {SDL_Rect{0,8,64,32},SDL_Rect{12,0,40,48}}) {
            seed();QCOMPARE(prepareSdlVideoBackground(renderer,texture,video,64,48),0);draw(video);
            for(int y=0;y<48;++y)for(int x=0;x<64;++x) {
                const bool covered=x>=video.x&&x<video.x+video.w&&y>=video.y&&y<video.y+video.h;
                QCOMPARE(pixel(x,y),covered?quint32(0x20c060):quint32(0));
            }
        }
    }
    void transparentTextureAndClipKeepTheClear() {
        const SDL_Rect full{0,0,64,48};
        QCOMPARE(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND),0);
        QCOMPARE(SDL_SetTextureAlphaMod(texture,128),0);
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);QCOMPARE(pixel(0,0),quint32(0));
        QCOMPARE(SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE),0);seed();
        const SDL_Rect clip{8,8,16,16};QCOMPARE(SDL_RenderSetClipRect(renderer,&clip),0);
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);
        QCOMPARE(SDL_RenderSetClipRect(renderer,nullptr),0);QCOMPARE(pixel(0,0),quint32(0));
    }
    void logicalSizeScaleAndUnknownGeometryKeepTheClear() {
        const SDL_Rect full{0,0,64,48};
        QCOMPARE(SDL_RenderSetLogicalSize(renderer,32,24),0);
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);
        QCOMPARE(SDL_RenderSetLogicalSize(renderer,0,0),0);QCOMPARE(pixel(0,0),quint32(0));
        seed();QCOMPARE(SDL_RenderSetScale(renderer,2,2),0);
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,64,48),0);
        QCOMPARE(SDL_RenderSetScale(renderer,1,1),0);QCOMPARE(pixel(0,0),quint32(0));
        seed();QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,0,0),0);QCOMPARE(pixel(0,0),quint32(0));
        seed();QCOMPARE(prepareSdlVideoBackground(renderer,texture,full,80,60),0);QCOMPARE(pixel(0,0),quint32(0));
    }
    void renderTargetsRetainTheClear() {
        auto *target=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_TARGET,64,48);
        QVERIFY(target);QCOMPARE(SDL_SetRenderTarget(renderer,target),0);seed();
        QCOMPARE(prepareSdlVideoBackground(renderer,texture,SDL_Rect{0,0,64,48},64,48),0);
        QCOMPARE(pixel(0,0),quint32(0));QCOMPARE(SDL_SetRenderTarget(renderer,nullptr),0);SDL_DestroyTexture(target);
    }
};
QTEST_GUILESS_MAIN(SdlBackgroundTests)
#include "sdl-background.moc"
