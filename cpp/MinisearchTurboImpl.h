#pragma once

#include <MinisearchTurboSpecJSI.h>

#include <memory>

namespace facebook::react {

class MinisearchTurboImpl
  : public NativeMinisearchTurboCxxSpec<MinisearchTurboImpl> {
public:
  MinisearchTurboImpl(std::shared_ptr<CallInvoker> jsInvoker);

  double multiply(jsi::Runtime& rt, double a, double b);
};

}
