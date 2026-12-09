#include <doctest/doctest.h>
#include <bit>
#include <cstdint>
#include <limits>
#include "model/ItemIcon.h"
#include "pack/PackItems.h"
using namespace tacz;
TEST_CASE("Slot identity remains usable on repeated render frames without a fresh update") {
    pack::SlotIconBinding binding{3,100,852,0,pack::ItemIdentity{pack::ItemKind::Ammo,{"tacz","762x39"}}};
    for (int frame=0;frame<180;++frame) CHECK(binding.matches(3,100,852,0));
    CHECK_FALSE(binding.matches(0,100,852,0)); CHECK_FALSE(binding.matches(4,100,852,0));
    CHECK_FALSE(binding.matches(3,101,852,0)); CHECK_FALSE(binding.matches(3,100,854,0));
    CHECK_FALSE(binding.matches(3,100,852,1));
    binding.owner=101; CHECK(binding.matches(3,101,852,0));
    auto clone=binding; clone.owner=0;
    CHECK(clone.matches(3,0,852,0)); // may request custom batch, not borrow another control's binding
    CHECK_FALSE(clone.matches(3,101,852,0)); // must resolve its actual owner before painting
    binding.identity.reset(); CHECK_FALSE(binding.matches(3,101,852,0));
}
TEST_CASE("Only cursor-specific UI controls may borrow the authoritative cursor stack") {
    CHECK(model::cursorIconControl("selected_item_icon"));
    CHECK(model::cursorIconControl("common.inventory_selected_icon"));
    CHECK(model::cursorIconControl("inventory_selected_icon_button"));
    CHECK_FALSE(model::cursorIconControl("item_icon"));
    CHECK_FALSE(model::cursorIconControl("grid_item_for_inventory"));
    CHECK_FALSE(model::cursorIconControl("hover_text"));
}
TEST_CASE("Cursor identity resolves with the 26.60 unselected slot sentinel") {
    pack::SlotCollectionIndex selected{"",-1},cursor{"cursor_items",0};
    CHECK(selected.index==-1);
    CHECK(selected.collection!=cursor.collection);
    CHECK(selected.index!=cursor.index);
    pack::ItemIdentity gun{pack::ItemKind::Gun,{"tacz","ak47"}};
    pack::CursorIconSource held{855,0,gun};
    // Production gate deliberately has no selected-slot input.
    CHECK(pack::cursorIconIdentity(true,true,855,0,held,held)==gun);
    pack::ItemIdentity ammo{pack::ItemKind::Ammo,{"tacz","762x39"}};
    pack::CursorIconSource rounds{856,3,ammo};
    CHECK(pack::cursorIconIdentity(true,true,856,3,rounds,rounds)==ammo);
}
TEST_CASE("Cursor identity requires cursor control controller and nonempty group and source") {
    pack::CursorIconSource held{855,0,pack::ItemIdentity{pack::ItemKind::Gun,{"tacz","ak47"}}};
    CHECK_FALSE(pack::cursorIconIdentity(false,true,855,0,held,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,false,855,0,held,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,std::nullopt,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,std::nullopt));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,std::nullopt,std::nullopt));
}
TEST_CASE("Cursor source must match renderer and group id and aux independently") {
    pack::CursorIconSource held{855,0,pack::ItemIdentity{pack::ItemKind::Gun,{"tacz","ak47"}}};
    CHECK_FALSE(pack::cursorIconIdentity(true,true,854,0,held,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,1,held,held));
    auto other=held; other.id=854;
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,other,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,other));
    other=held; other.aux=1;
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,other,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,other));
}
TEST_CASE("Cursor identity conflicts and missing NBT fail closed without another source") {
    pack::CursorIconSource held{855,0,pack::ItemIdentity{pack::ItemKind::Gun,{"tacz","ak47"}}};
    auto other=held; other.identity=pack::ItemIdentity{pack::ItemKind::Gun,{"tacz","m4a1"}};
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,other));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,other,held));
    other=held; other.identity->kind=pack::ItemKind::Ammo;
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,other));
    other=held; other.identity.reset();
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,held,other));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,other,held));
    CHECK_FALSE(pack::cursorIconIdentity(true,true,855,0,other,other));
}
TEST_CASE("Flying icons use native eased slot scale without normalizing or adding an alpha curve") {
    CHECK(model::flyingIconSize(275.49625f,230.58562f,1.0f)==16.0f);
    CHECK(model::flyingIconSize(0,0,1.125f)==18.0f);
    CHECK(model::flyingIconSize(-8,4,0.5f)==8.0f);
    CHECK(model::flyingIconSize(0,0,0.1f)==1.6f);
    CHECK(model::flyingIconSize(0,0,16)==256.0f);
    // The native renderer supplies the quintic-eased result. Preserve every
    // incoming intermediate scale; this is not an engine animation integration test.
    for (int i=0;i<=100;++i) {
        float t=i/100.0f,u=t-1,eased=1+u*u*u*u*u;
        float scale=1.0f+(1.125f-1.0f)*eased;
        CHECK(model::flyingIconSize(100+eased*40,50-eased*20,scale)==16*scale);
    }
}
TEST_CASE("Unusable flying arguments select native fallback, including zOrder bits mistaken for scale") {
    auto nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    for (float scale:{0.0f,-1.0f,0.099f,16.001f,nan,inf,-inf,
        std::numeric_limits<float>::denorm_min(),std::bit_cast<float>(uint32_t{23})})
        CHECK_FALSE(model::flyingIconSize(275.49625f,230.58562f,scale));
    CHECK_FALSE(model::flyingIconSize(nan,0,1));
    CHECK_FALSE(model::flyingIconSize(0,nan,1));
    CHECK_FALSE(model::flyingIconSize(inf,0,1));
    CHECK_FALSE(model::flyingIconSize(0,-inf,1));
}
TEST_CASE("Split drag retains held group cursor identity when cursor slot item is empty") {
    pack::ItemIdentity ammo{pack::ItemKind::Ammo,{"tacz","762x39"}};
    pack::CursorIconSource held{856,3,ammo};
    CHECK_FALSE(pack::cursorIconIdentity(true,true,856,3,held,std::nullopt,false));
    CHECK(pack::cursorIconIdentity(true,true,856,3,held,std::nullopt,true)==ammo);
    CHECK_FALSE(pack::cursorIconIdentity(true,true,856,2,held,std::nullopt,true));
    CHECK_FALSE(pack::cursorIconIdentity(false,true,856,3,held,std::nullopt,true));
    CHECK_FALSE(pack::cursorIconIdentity(true,false,856,3,held,std::nullopt,true));
    pack::CursorIconSource noNbt{856,3,std::nullopt};
    CHECK_FALSE(pack::cursorIconIdentity(true,true,856,3,noNbt,std::nullopt,true));
}
