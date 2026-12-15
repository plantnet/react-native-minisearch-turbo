#import <Foundation/Foundation.h>
#import "MinisearchTurboImpl.h"
#import <ReactCommon/CxxTurboModuleUtils.h>

@interface MinisearchTurboOnLoad : NSObject
@end

@implementation MinisearchTurboOnLoad

using namespace facebook::react;

+ (void)load
{
  registerCxxModuleToGlobalModuleMap(
    std::string(MinisearchTurboImpl::kModuleName),
    [](std::shared_ptr<CallInvoker> jsInvoker) {
      return std::make_shared<MinisearchTurboImpl>(jsInvoker);
    }
  );
}

@end
