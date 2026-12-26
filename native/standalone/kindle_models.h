/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdbool.h>
#include <string.h>

// Match the device codes supplied by the pinned FBInk device table.
// FBInk selects the appropriate EPDC ioctl and waveform for each platform.
static inline const char *kw_model(const char *code,bool mtk) {
    static const struct { const char *code,*name; bool mtk; } models[]={
        {"Bourbon","Basic-2014",false},
        {"Icewine","Voyage",false},
        {"Celeste","KPW1",false}, {"Whitney","Kindle-Touch",false},
        {"Pinot","KPW2",false},
        {"Muscat","KPW3",false},
        {"SeaBreeze","Colorsoft",true},
        {"Julep","Colorsoft-2",true},
        {"Eanab","Basic-2016",false}, {"Jaeger","Basic-2019",false},
        {"Whisky","KO1",false}, {"Cognac","KO2",false},
        {"Stinger","KO3",false}, {"Moonshine","KPW4",false},
        {"Malbec","KPW5",true}, {"Cava","Basic-2022",true},
        {"Rossini","Basic-2024",true}, {"Sangria","KPW6",true},
        {"Barolo","Scribe-2022",true}, {"Pisco","Scribe-2024",true},
        {"Paloma","Scribe-2025",true}, {"Calvados","Scribe-Colorsoft",true}
    };
    for(size_t i=0;i<sizeof(models)/sizeof(models[0]);++i)
        if(models[i].mtk==mtk&&!strcmp(code,models[i].code))return models[i].name;
    return NULL;
}
