// The liveUnrealViewport command: one entry point for MEL and Python.
//   -connect / -disconnect / -status   connection control; each returns
//                                      "connected" or "disconnected"
//   -fullSync, -bake <node>, -pullCamera <camera or "">, -loadLevel <path>
//                                      UE commands sent with the next request
#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>

namespace luv {

class LuvCommand : public MPxCommand {
public:
    static const char* kName;
    static void* creator() { return new LuvCommand(); }
    static MSyntax newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool isUndoable() const override { return false; }
};

}  // namespace luv
