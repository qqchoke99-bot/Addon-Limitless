#include <doctest/doctest.h>
#include <initializer_list>
#include "model/HeldLighting.h"

namespace {
struct Screen { int sky=15,block=15; };
struct Context { float mFrameAlpha=.25f; };
struct Player { int sky=0,block=0; };
struct Manager {
    Screen* screen=nullptr;
    Context* context=nullptr;
    Player* player=nullptr;
    float alpha=0;
    int calls=0;
    void setupShaderParameters(Screen& s,Context& c,Player& p,float a) {
        screen=&s; context=&c; player=&p; alpha=a; ++calls;
        s.sky=p.sky; s.block=p.block; // fake native sampling; NOT a GPU test
    }
};
}
TEST_CASE("held lighting forwards current player context and interpolation to native setup") {
    Manager manager; Screen screen; Context context; Player player;
    for (auto levels:{Player{0,0},Player{15,0},Player{0,12},Player{3,7}}) {
        player=levels;
        tacz::model::setupHeldLighting(manager,screen,context,player);
        CHECK(manager.screen==&screen); CHECK(manager.context==&context); CHECK(manager.player==&player);
        CHECK(manager.alpha==context.mFrameAlpha);
        CHECK(screen.sky==levels.sky); CHECK(screen.block==levels.block);
        context.mFrameAlpha+=.125f;
    }
    CHECK(manager.calls==4);
}
TEST_CASE("held arm lighting resamples after fullbright effects without a pose rebuild") {
    Manager manager; Screen screen; Context context; Player player{0,2};
    tacz::model::setupHeldLighting(manager,screen,context,player); // gun
    screen={15,15}; // intervening fullbright muzzle constants
    player={1,0};
    tacz::model::setupHeldLighting(manager,screen,context,player); // cached arms
    CHECK(screen.sky==1); CHECK(screen.block==0); CHECK(manager.calls==2);
}

TEST_CASE("held normal materials use vanilla lit cutout and blend without resolving moving blocks") {
    struct Field { int value; int const& get() const { return value; } };
    struct Renderer { Field mMatAlphaBlock{10},mMatBlendBlock{11}; } renderer;
    int movingCalls=0;
    auto unavailable=[&](bool) -> int const* { ++movingCalls; return nullptr; };
    CHECK(tacz::model::heldMaterial(renderer,0,false,unavailable)==&renderer.mMatAlphaBlock.value);
    CHECK(tacz::model::heldMaterial(renderer,0,true,unavailable)==&renderer.mMatBlendBlock.value);
    CHECK(movingCalls==0);
}

TEST_CASE("held material backend transitions preserve PBR cutout and blended sources") {
    struct Field { int value; int const& get() const { return value; } };
    struct Renderer { Field mMatAlphaBlock{10},mMatBlendBlock{11}; } renderer;
    int cutout=20,blend=21,movingCalls=0;
    auto moving=[&](bool blended) -> int const* { ++movingCalls; return blended ? &blend : &cutout; };
    for (int lighting:{0,2,1,0,1,2}) {
        CHECK(tacz::model::heldMaterial(renderer,lighting,false,moving)==(lighting==0 ? &renderer.mMatAlphaBlock.value : &cutout));
        CHECK(tacz::model::heldMaterial(renderer,lighting,true,moving)==(lighting==0 ? &renderer.mMatBlendBlock.value : &blend));
    }
    CHECK(movingCalls==8);
}
