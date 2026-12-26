/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../fbink_rotation.h"
#include <assert.h>
#include "../kindle_models.h"

static void check_screen(unsigned width,unsigned height)
{
    const kw_rotation_rect mark = {20, 40, 30, 4};
    const kw_rotation_rect expected[] = {
        {20, 40, 30, 4}, {width-44, 20, 4, 30},
        {width-50, height-44, 30, 4}, {40, height-50, 4, 30}
    };
    for (unsigned turn = 0; turn < 4; ++turn) {
        const kw_rotation_rect screen = {0, 0, turn % 2 ? height : width,
                                                turn % 2 ? width : height};
        const kw_rotation_rect refresh = kw_to_framebuffer(width, height, turn, screen);
        assert(refresh.x == 0 && refresh.y == 0);
        assert(refresh.width == width && refresh.height == height);
        const kw_rotation_rect area = kw_to_framebuffer(width, height, turn, mark);
        assert(area.x == expected[turn].x && area.y == expected[turn].y);
        assert(area.width == expected[turn].width && area.height == expected[turn].height);
        for (unsigned y = mark.y; y < mark.y + mark.height; ++y) {
            for (unsigned x = mark.x; x < mark.x + mark.width; ++x) {
                const kw_rotation_rect pixel = kw_to_framebuffer(width, height, turn,
                                                               (kw_rotation_rect){x, y, 1, 1});
                assert(pixel.x >= area.x && pixel.x < area.x + area.width);
                assert(pixel.y >= area.y && pixel.y < area.y + area.height);
            }
        }
    }
}

int main(void)
{
    assert(!strcmp(kw_model("Eanab",false),"Basic-2016"));
    assert(!strcmp(kw_model("Jaeger",false),"Basic-2019"));
    assert(!kw_model("Eanab",true)&&!kw_model("Jaeger",true));
    assert(!strcmp(kw_model("Whisky",false),"KO1"));
    assert(!strcmp(kw_model("Cognac",false),"KO2"));
    assert(!strcmp(kw_model("Stinger",false),"KO3"));
    assert(!strcmp(kw_model("Moonshine",false),"KPW4"));
    assert(kw_model("Barolo",true)&&kw_model("Pisco",true));
    assert(kw_model("Paloma",true)&&kw_model("Calvados",true));
    assert(!kw_model("Unknown",true)&&!kw_model("Stinger",true));
    assert(!strcmp(kw_model("Bourbon",false),"Basic-2014")&&!kw_model("Bourbon",!false));
    assert(!strcmp(kw_model("Icewine",false),"Voyage")&&!kw_model("Icewine",!false));
    assert(!strcmp(kw_model("Muscat",false),"KPW3")&&!kw_model("Muscat",!false));
    assert(!strcmp(kw_model("SeaBreeze",true),"Colorsoft")&&!kw_model("SeaBreeze",!true));
    assert(!strcmp(kw_model("Julep",true),"Colorsoft-2")&&!kw_model("Julep",!true));
    assert(!strcmp(kw_model("Pinot",false),"KPW2")&&!kw_model("Pinot",true));
    assert(!strcmp(kw_model("Celeste",false),"KPW1")&&!kw_model("Celeste",true));
    assert(!strcmp(kw_model("Whitney",false),"Kindle-Touch")&&!kw_model("Whitney",true));
    check_screen(758,1024);
    check_screen(600,800);
    check_screen(1264,1680);
    check_screen(1860,2480);
    check_screen(1980,2640);
    check_screen(1236,1648);
    check_screen(1072,1448);
    check_screen(1272,1696);
}
