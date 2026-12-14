#pragma once

#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

class NOVEXInfo : public Object {
    GDCLASS(NOVEXInfo, Object);

    static NOVEXInfo *singleton;

protected:
    static void _bind_methods();

public:
    static NOVEXInfo *get_singleton();

    NOVEXInfo();
    ~NOVEXInfo();

    String engine_name() const;
    String engine_version() const;
    Dictionary get_build_information() const;
};
