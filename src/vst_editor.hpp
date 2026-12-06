#pragma once
#include "core.hpp"
namespace Steinberg::Vst {class IEditController;}
namespace te {
class VstEditor {
    struct Impl;
    std::unique_ptr<Impl> state;
public:
    explicit VstEditor(Steinberg::Vst::IEditController*,bool human=false);
    void show();
    ~VstEditor();
    J screenshot();
    J action(const J&);
    J selectFile(const fs::path&);
    bool hasDialog() const;
};
}
