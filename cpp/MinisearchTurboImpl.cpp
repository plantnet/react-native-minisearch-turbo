#include "MinisearchTurboImpl.h"

namespace facebook::react {

MinisearchTurboImpl::MinisearchTurboImpl(
  std::shared_ptr<CallInvoker> jsInvoker
)
  : NativeMinisearchTurboCxxSpec(std::move(jsInvoker)) {}

double MinisearchTurboImpl::multiply(
  jsi::Runtime& rt,
  double a,
  double b
) {
  return a * b;
}

}
