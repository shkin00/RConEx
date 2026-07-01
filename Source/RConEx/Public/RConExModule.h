#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FRConExServer;

class FRConExModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	TUniquePtr<FRConExServer> Server;
};
