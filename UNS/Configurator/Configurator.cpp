/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2010-2026 Intel Corporation
 */
#include "Configurator.h"
#include "LoadedServices.h"
#include "DependancyManager.h"

#include "Tools.h"
#include "UNSEventsDefinition.h"

#include "LMEClient.h"
#include "AMTHICommand.h"
#include "GetFWVersionCommand.h"
#include "GetFWCapsCommand.h"
#include "MNGIsChangeToAMTEnabledCommand.h"
#include "GMSExternalLogger.h"
#ifdef WIN32
#include <Dbt.h>
#endif // WIN32

#include "DataStorageGenerator.h"

//Wsman
#include "SyncIpClient.h"
#include "TimeSynchronizationClient.h"
#include "WifiPortClient.h"
#include "WlanWSManClient.h"
#include "AMTFCFHWSmanClient.h"

#include <cstdint>
#include <chrono>
#include <thread>
#ifdef WIN32
//Change to #include <Powersetting.h> in VS 2015
#include <PowrProf.h>
#endif
#include <memory>

static const int NUM_RETRIES = 3;
static const long long LME_EXISTS_LOOP_DELAY = 200;

//check if LME exists in FW
//to be used only BEFORE starting PortForwardingService
bool Configurator::IsLMEExists() const
{
	auto res = true;
	FuncEntryExit<decltype(res)> fee(this, L"IsLMEExists", res);

	for (int i = 1; i <= NUM_RETRIES; i++)
	{
		UNS_DEBUG(L"Trial # %d\n", i);

		try
		{
			Intel::MEI_Client::LME_Client::LMEClient heci;
			heci.Connect(); // heci init succeeded => LME exists
			UNS_DEBUG(L"heci Init succeeded\n");
			return res;
		}
		catch (const Intel::MEI_Client::MEIClientExceptionNoClient& e)
		{
			UNS_WARNING(L"Heci init failed, LME doesn't exist. %C\n", e.what());
			res = false;
			return res;
		}
		catch (const Intel::MEI_Client::MEIClientException& e)
		{
			// heci init failed with another error than missing LME - retry a few times before defining as failure
			UNS_ERROR(L"Heci init failed. %C\n", e.what());
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(LME_EXISTS_LOOP_DELAY));
	}

	// heci init failed with another error than missing LME
	UNS_ERROR(L"LME doesn't exist - too many Heci init retries.\n");
	res = false;
	return res;
}

void GetSkuAndBrand(Intel::MEI_Client::MKHI_Client::MKHI_PLATFORM_TYPE& platform, bool& stateData_Amt)
{
	Intel::MEI_Client::MKHI_Client::GetFWCapsCommand getFeaturesStateCommand(Intel::MEI_Client::MKHI_Client::FEATURES_ENABLED);
	Intel::MEI_Client::MKHI_Client::GetPlatformTypeCommand getPlatformTypeCommand;

	auto stateData = getFeaturesStateCommand.getResponse();
	stateData_Amt = stateData.Fields.Amt;
	platform = getPlatformTypeCommand.getResponse();
}

static const int CONFIGURATOR_CHECK_RETRIES = 3; // Retry if wsman fails (usually with timeout)

//check if service SharedStaticIP should be loaded
bool CheckSharedStaticIPLoad(unsigned int portForwardingPort)
{
	bool sharedStaticIP = false;
	UNS_DEBUG(L"Configurator:CheckSharedStaticIPLoad\n");

	bool ret = false;
	for (int i = 0; i < CONFIGURATOR_CHECK_RETRIES; i++)
	{
		try
		{
			SyncIpClient syncIpClient(portForwardingPort);
			ret = syncIpClient.GetSharedStaticIpState(&sharedStaticIP);
			if (ret)
				break;
			UNS_ERROR(L"Configurator:: getSharedStaticIpState failed to receive current state\n");
		}
		catch (const std::exception& exc)
		{
			UNS_WARNING(L"Configurator::CheckSharedStaticIPLoad SyncIpClient threw exception %C\n", exc.what());
		}
	}
	UNS_DEBUG(L"Configurator:CheckSharedStaticIPLoad %d\n", sharedStaticIP);
	return ret && sharedStaticIP;
}

//check if service Timesync should be loaded
bool CheckTimeSyncStateLoad(unsigned int portForwardingPort)
{
	bool timeSyncState = false;
	UNS_DEBUG(L"Configurator::CheckTimeSyncStateLoad\n");

	bool ret = false;
	for (int i = 0; i < CONFIGURATOR_CHECK_RETRIES; i++)
	{
		try
		{
			TimeSynchronizationClient timeClient(portForwardingPort);
			ret = timeClient.GetLocalTimeSyncEnabledState(timeSyncState);
			if (ret)
				break;
			UNS_ERROR(L"Configurator: GetLocalTimeSyncEnabledState failed to receive current state\n");
		}
		catch (const std::exception& exc)
		{
			UNS_WARNING(L"Configurator::CheckTimeSyncStateLoad TimeSynchronizationClient threw exception %C\n", exc.what());
		}
	}
	UNS_DEBUG(L"Configurator::CheckTimeSyncStateLoad %d\n", timeSyncState);
	return ret && timeSyncState;
}

bool CheckFWCIRAWorkaround(unsigned int portForwardingPort)
{
	UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround\n");

	DataStorageWrapper& ds = DSinstance();

	unsigned long state = 0;
	if (!ds.GetDataValue(FWCIRAWorkaround, state, true))
	{
		UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround Failed to get workaround timeout\n");
		return false;
	}

	if (state < 0x01 || state > 0xFE)
	{
		UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround disabled, timeout 0x%x out of range\n", state);
		return false;
	}

	state = Intel::MEI_Client::AMTHI_Client::PROVISIONING_STATE_PRE;
	if (!ds.GetDataValue(AMT_PROVISIONING_STATE_S, state, true))
	{
		UNS_ERROR(L"Configurator::CheckFWCIRAWorkaround Failed to get provisioning state\n");
		return false;
	}

	if (state == Intel::MEI_Client::AMTHI_Client::PROVISIONING_STATE_PRE)
	{
		UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround disabled, unprovisioned\n");
		return false;
	}

	try
	{
		Intel::MEI_Client::Manageability_Client::MNGIsChangeToAMTEnabledCommand cmd;
		Intel::MEI_Client::Manageability_Client::IsChangedEnabledResponse res = cmd.getResponse();
		UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround %d\n", !res.CIRAPeriodicTimerFix);
		if (res.CIRAPeriodicTimerFix)
		{
			UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround disabled, FW is fixed\n");
			return false;
		}
	}
	catch (const Intel::MEI_Client::MEIClientException &exc)
	{
		UNS_ERROR(L"Configurator::CheckFWCIRAWorkaround MNGIsChangeToAMTEnabledCommand failed %C\n", exc.what());
		return false;
	}
	catch (const std::exception	&exc)
	{
		UNS_ERROR(L"Configurator::CheckFWCIRAWorkaround MNGIsChangeToAMTEnabledCommand failed %C\n", exc.what());
		return false;
	}

	for (int i = 0; i < CONFIGURATOR_CHECK_RETRIES; i++)
	{
		try
		{
			short exists = false;
			AMTFCFHWSmanClient ciraClient(portForwardingPort);
			if (!ciraClient.periodicAllDayPolicyExists(&exists))
			{
				continue;
			}
			if (!exists)
			{
				UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround disabled, no periodic all day policy\n");
				return false;
			}
			if (!ciraClient.userInitiatedPolicyRuleExists(&exists))
			{
				continue;
			}
			if (!exists)
			{
				UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround disabled, no user initiated policy\n");
				return false;
			}
			UNS_DEBUG(L"Configurator::CheckFWCIRAWorkaround enabled\n");
			return true;
		}
		catch (const std::exception& exc)
		{
			UNS_WARNING(L"Configurator::CheckFWCIRAWorkaround AMTFCFHWSmanClient threw exception %C\n", exc.what());
		}
	}
	UNS_ERROR(L"Configurator::CheckFWCIRAWorkaround disabled, failed to receive policy\n");
	return false;
}

#ifdef WIN32
namespace
{
	bool CheckIfServiceInstalled(const ACE_TString & ServiceName)
	{
		bool result = false;

		auto h_scm = OpenSCManager(nullptr, nullptr, SC_MANAGER_CONNECT);
		if (h_scm == nullptr)
		{
			return false;
		}

		auto h_service = OpenService(h_scm, ServiceName.c_str(), SERVICE_INTERROGATE);
		if (h_service != nullptr)
		{
			CloseServiceHandle(h_service);
			result = true;
		}
		CloseServiceHandle(h_scm);
		return result;
	}
}

//check if service WiFiProfileSync should be loaded
bool CheckWiFiProfileSyncRequired(unsigned int portForwardingPort)
{
	bool enabled;
	UNS_DEBUG(L"Configurator::CheckWiFiProfileSyncRequired\n");

	try
	{
		WifiPortClient WifiPort(portForwardingPort);
		size_t ports = 0;
		bool ret = WifiPort.PortsNum(ports);
		if (!ret)
			UNS_ERROR(L"Configurator:: WifiPort failed to receive current state\n");

		UNS_DEBUG(L"Configurator:: WifiPort found %d ports\n", ports);
		if (ports == 0) {
			enabled = false;
			return enabled;
		}

		WlanWSManClient WlanWSMan(portForwardingPort);
		enabled = true;
		ret = WlanWSMan.LocalProfileSynchronizationEnabled(enabled);
		if (!ret)
			UNS_ERROR(L"Configurator:: WlanWSMan failed to receive current state\n");
		if (!enabled) {
			UNS_DEBUG(L"Configurator:: LocalProfileSynchronization disabled in FW\n");
			return enabled;
		}
	}
	catch (const std::exception& exc)
	{
		UNS_WARNING(L"Configurator:: WlanWSManClient/WifiPortClient threw exception %C\n", exc.what());
		return false;
	}

	enabled = !CheckIfServiceInstalled(ACE_TEXT("EvtEng"));
	if (!enabled)
		UNS_DEBUG(L"Configurator:: Have ProSet, LocalProfileSynchronization disabled\n");

	return enabled;
}
#else // WIN32
bool CheckWiFiProfileSyncRequired(unsigned int)
{
	bool enabled;
	UNS_DEBUG(L"Configurator::CheckWiFiProfileSyncRequired\n");

	UNS_DEBUG(L"Configurator:: WiFiProfileSync supported only on Windows\n");
	enabled = false;
	return enabled;
}
#endif // WIN32

bool CheckWatchdogRequired(unsigned int)
{
	UNS_DEBUG(L"Configurator::CheckWatchdogRequired\n");
	DataStorageWrapper& ds = DSinstance();
	unsigned long state = Intel::MEI_Client::AMTHI_Client::PROVISIONING_STATE_PRE;
	if (!ds.GetDataValue(AMT_PROVISIONING_STATE_S, state, true))
	{
		UNS_ERROR(L"Failed to get provisioning state\n");
		return false;
	}
	return (state == Intel::MEI_Client::AMTHI_Client::PROVISIONING_STATE_POST);
}

#ifdef WIN32
namespace
{
	typedef decltype(PowerReadACValue) PowerReadXXValue;

	std::unique_ptr<uint8_t[]> ReadValue(PowerReadXXValue ReadFunc, DWORD * dataSize)
	{
		*dataSize = 0;

		DWORD dwRet = ReadFunc(
			nullptr,
			&GUID_TYPICAL_POWER_SAVINGS,
			&NO_SUBGROUP_GUID,
			&GUID_LOCK_CONSOLE_ON_WAKE,
			nullptr,
			nullptr,
			dataSize
		);
		std::unique_ptr<uint8_t[]> data;

		while (dwRet == ERROR_MORE_DATA ||
			(dwRet == ERROR_SUCCESS && data == nullptr)) // for some reason call to PowerReadXXValue above returns ERROR_SUCCESS instead ERROR_MORE_DATA
		{
			data.reset(new uint8_t[*dataSize]);

			dwRet = ReadFunc(
				nullptr,
				&GUID_TYPICAL_POWER_SAVINGS,
				&NO_SUBGROUP_GUID,
				&GUID_LOCK_CONSOLE_ON_WAKE,
				nullptr,
				data.get(),
				dataSize
			);
		}
		return dwRet == ERROR_SUCCESS ? std::move(data) : nullptr;
	}
}


bool Configurator::PasswordOnWakeupDisabled() const
{
	bool result = false;
	FuncEntryExit<decltype(result)> fee(this, L"PasswordOnWakeupDisabled", result);

	SYSTEM_POWER_STATUS sPS = { 0 };
	auto res = GetSystemPowerStatus(
		&sPS
		);
	if (res == 0)
		return result;

	if (sPS.ACLineStatus == 255)
		return result;

	DWORD dataSize = 0;

	auto acdcRes = ReadValue( (sPS.ACLineStatus == 1) ? PowerReadACValue : PowerReadDCValue, &dataSize);

	if (acdcRes == nullptr)
		return result;

	if (dataSize != sizeof(DWORD))
		return result;

	result = *reinterpret_cast<DWORD*>(acdcRes.get()) == 0;
	return result;
}
#else
bool Configurator::PasswordOnWakeupDisabled() const { return true;}
#endif

int Configurator::init (int argc, ACE_TCHAR *argv[])
{
	FuncEntryExit<void> fee(this, L"init");

	int ret = initSubService(argc, argv);
	if (ret)
		return ret;

	//add to the map, services that demand special test before loading
	//the test will be performed in the start of the service (is StartAceService())
	m_checkLoadMap[GMS_SHAREDSTATICIPSERVICE] = CheckSharedStaticIPLoad;
	m_checkLoadMap[GMS_TIMESYNCSERVICE] = CheckTimeSyncStateLoad;
	m_checkLoadMap[GMS_WIFIPROFILESYNCSERVICE] = CheckWiFiProfileSyncRequired;
	m_checkLoadMap[GMS_WATCHDOGSERVICE] = CheckWatchdogRequired;
	m_checkLoadMap[GMS_FWCIRAWORKAROUNDSERVICE] = CheckFWCIRAWorkaround;

	deferredResumeTimerId_ = -1;

	LoadedServices *svc = theLoadedServices::instance();
	if (svc == NULL)
	{
		UNS_CRITICAL(L"Configurator couldn't initialize LoadedServices, FATAL ERROR!!\n");
		return -1;
	}

	AsyncActivationManager *mng = theAsyncActivationManager::instance();
	if (mng == NULL)
	{
		UNS_CRITICAL(L"Configurator couldn't initialize AsyncActivationManager, FATAL ERROR!!\n");
		return -1;
	}

	DependencyManager* depMan = theDependencyManager::instance();
	if(depMan == NULL)
	{
		UNS_CRITICAL(L"Configurator couldn't initialize DependancyManager, FATAL ERROR!!\n");
		return -1;
	}
	depMan->ReadDependencies();

	ServicesBatchCommand::SetServicesManager(this);

	UNS_DEBUG(L"Success\n");
	return 0;
}

int Configurator::fini (void)
{
	FuncEntryExit<void> fee(this, L"fini");
	
	// Call base class fini() first for common cleanup
	int ret = GmsSubService::fini();
	
	// Clear Configurator's specific task queue
	while (!m_nextTasks.empty()) {
		m_nextTasks.pop();
	}
	
	// Clean up Configurator-specific singletons
	theDependencyManager::close();
	theLoadedServices::close();

	UNS_DEBUG(L"Success\n");
	return ret;
}


void Configurator::HandleAceMessage(int type, MessageBlockPtr &mbPtr)
{
	FuncEntryExit<void> fee(this, L"Configurator::HandleAceMessage");

	switch (type) {
			case MB_ME_CONFIGURED:
			{
				UNS_DEBUG(L"ME_CONFIGURED\n");
				sendAlertIndicationMessage(CATEGORY_GENERAL, EVENT_PROVISIONING, ACE_TEXT("Intel(R) ME configured"));
			}
			break;
		case MB_SERVICE_STATUS_CHANGED:
			{
				UNS_DEBUG(L"SERVICE_STATUS_CHANGED\n");
				ServiceStatus* statusMChangeMsg = dynamic_cast<ServiceStatus*> (mbPtr->data_block());
				if (statusMChangeMsg == NULL)
				{
					UNS_ERROR(L"Invalid Status Change Message\n");
					return;
				}
				ACE_TString serviceName = statusMChangeMsg->serviceName;
				SERVICE_STATUS_TYPE status = statusMChangeMsg->status;
				statusMChangeMsg->release();//TODO::to remove it when we use GMS_COMMON dll
				mbPtr->replace_data_block(new ACE_Data_Block());
				UNS_DEBUG(L"serviceName: %s, status: %d\n", serviceName.c_str(), status);
				ChangeServiceState(serviceName, status);
			}break;
		case MB_TASK_COMPLETED:
			{
				//Add the dummy services dependency which was removed back
				UNS_DEBUG(L"TASK_COMPLETED\n");
				if (m_onToggleService)
				{
					theDependencyManager::instance()->AddDummyDependencies(m_toggeledService);
					m_toggeledService.clear();
				}

				UNS_DEBUG(L"Message type %d process completed\n", m_inProcessType);
				m_onToggleService = m_inProcess = false;
				if(!m_nextTasks.empty())
				{
					MessageBlockPtr mb_ptr(m_nextTasks.front()->duplicate());
					m_nextTasks.pop();
					ExecuteTask(mb_ptr);
				}
			}break;
		default:
			ExecuteTask(mbPtr);
	}
}

const ACE_TString Configurator::name()
{
	return GMS_CONFIGURATOR;
}

bool Configurator::StartAceService(const ACE_TString &serviceName)
{
	FuncEntryExit<void> fee(this, L"StartAceService");
	UNS_DEBUG(L"StartAceService: %s\n", serviceName.c_str());

	if (theLoadedServices::instance()->IsLoaded(serviceName))
	{
		UNS_ERROR(L"Trying to start already started service %s\n", serviceName.c_str());
		return false;
	}

	// we need to check using Wsman query if the service should be loaded
	bool needSpecialCheck = (m_checkLoadMap.find(serviceName) != m_checkLoadMap.end());

	if (needSpecialCheck)
	{
		UNS_DEBUG(L"%s: needSpecialCheck\n", serviceName.c_str());

		if (!m_mainService->GetPortForwardingPort()) {
			UNS_DEBUG(L"%s: Port Forwarding did not start yet, delay StartAceService operation till Port Forwarding start.\n", serviceName.c_str());
			theLoadedServices::instance()->RemoveServiceToLoad(serviceName);
			theLoadedServices::instance()->UnlockService(serviceName);
			theLoadedServices::instance()->AddServiceToWaitForPfw(serviceName);
			return true;
		}

		CheckLoadFunc *checkLoadFunc = m_checkLoadMap[serviceName];
		if (checkLoadFunc && !checkLoadFunc(m_mainService->GetPortForwardingPort())){ //if the service should not be loaded
			if(m_onToggleService == true)
				return false;
			else
			{
				UNS_DEBUG(L"the requested service %s should not start.\n", serviceName.c_str());
				theLoadedServices::instance()->RemoveServiceToLoad(serviceName);
				theLoadedServices::instance()->UnlockService(serviceName);
				return true;
			}
		}
	}

	return m_mainService->StartAceService(serviceName);
}

bool Configurator::StopAceService(const ACE_TString &serviceName)
{
	bool res = false;
	FuncEntryExit<decltype(res)> fee(this, L"StopAceService", res);

	if (!theLoadedServices::instance()->IsLoaded(serviceName))
	{
		UNS_ERROR(L"Trying to stop not running service %s\n", serviceName.c_str());
		return res;
	}

	if (theLoadedServices::instance()->IsActive(serviceName))
	{
		UNS_DEBUG(L"Deactivating %s\n", serviceName.c_str());

		MessageBlockPtr mbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
		mbPtr->data_block(new StopServiceDataBlock(m_meiEnabled));
		mbPtr->msg_type(MB_STOP_SERVICE);
		mbPtr->msg_priority(5); //This message should be with the highest priority
		res = m_mainService->sendMessage(serviceName, mbPtr);
		UNS_DEBUG(L"sendMessage stop service %d\n", res);
		return res;
	}

	//brutally killing - the service is loaded but not active
	FiniAceService(serviceName);

	res = true;
	return res;
}

bool Configurator::SuspendAceService(const ACE_TString &serviceName)
{
	FuncEntryExit<void> fee(this, L"SuspendAceService");
	if (theLoadedServices::instance()->IsActive(serviceName))
	{
		UNS_DEBUG(L"Deactivating %s\n", serviceName.c_str());

		MessageBlockPtr mbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
		mbPtr->data_block(new ACE_Data_Block());
		mbPtr->msg_type(MB_SUSPEND_SERVICE);
		mbPtr->msg_priority(5); //This message should be with the highest priority
		return m_mainService->sendMessage(serviceName,mbPtr);
	}

	return false;
}

bool Configurator::ResumeAceService(const ACE_TString &serviceName)
{
	return m_mainService->ResumeAceService(serviceName);
}

int Configurator::handle_timeout (const ACE_Time_Value &current_time,const void *arg)
{
	FuncEntryExit<void> fee(this, L"handle_timeout");
	UNS_DEBUG(L"%s service  arg=%Lu\n",name().c_str(), arg);
	if (arg == &deferredResumeTimerId_)
	{
		deferredResumeTimerId_ = -1;
		MessageBlockPtr mbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
		mbPtr->msg_type(MB_DEFERRED_RESUME);
		mbPtr->msg_priority(4);//priority higher than other messages (except stop service).
		GmsService::putq_timeout(this, name(), mbPtr);
		return -1;
	}
	if (m_scanningNum<NUM_RETRIES)
	{
		ScanConfiguration();
		m_scanningNum++;
	}
	else
	{
		gmsSubServiceReactor.cancel_timer(this);
		StopAllServices();
		TaskCompleted();
	}
	return 0;
}

void Configurator::StopAllServices(bool stopMainService)
{
	FuncEntryExit<void> fee(this, L"StopAllServices" );

	m_needToStop = stopMainService;

	ServicesBatchStopCommand stopMisc;
	NamesList remainingServices;
	theLoadedServices::instance()->GetAllLoadedServices(remainingServices);
	if(!remainingServices.empty())
	{
		if(stopMisc.Execute(remainingServices) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
			TaskCompleted();
	}
	else if(stopMainService)
		m_mainService->SetStop();

	m_mainService->SetStopped(stopMainService);

	UNS_DEBUG(L"StopAll done\n");

	if(remainingServices.empty())
		TaskCompleted();
}

bool Configurator::SuspendResumeAllServices(const ServicesBatchCommand &command)
{
	FuncEntryExit<void> fee(this, L"SuspendResumeAllServices");

	NamesList loadedServices;
	theLoadedServices::instance()->GetAllLoadedServices(loadedServices);
	if(command.Execute(loadedServices) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
	{
		TaskCompleted();
		return false;
	}
	return true;
}

int Configurator::SuspendAllServices()
{
	FuncEntryExit<void> fee(this, L"SuspendAllServices");
	ServicesBatchSuspendCommand suspendAll;
	return SuspendResumeAllServices(suspendAll);
}

bool Configurator::ResumeAllServices()
{
	FuncEntryExit<void> fee(this, L"ResumeAllServices");
	ServicesBatchResumeCommand resumeAll;
	return SuspendResumeAllServices(resumeAll);
}


namespace
{
	Intel::MEI_Client::MKHI_Client::GET_FW_VER_RESPONSE GetFwVersion()
	{
		try
		{
			Intel::MEI_Client::MKHI_Client::GetFWVersionCommand getFWVersionCommand;
			Intel::MEI_Client::MKHI_Client::GET_FW_VER_RESPONSE res = getFWVersionCommand.getResponse();
			UNS_DEBUG(L"FW Version %d.%d.%d.%d\n", res.FTMajor, res.FTMinor, res.FTHotFix, res.FTBuildNo);
			return res;
		}
		catch (std::exception& e)
		{
			UNS_ERROR(L"Could not get FW version. %C\n", e.what());
			Intel::MEI_Client::MKHI_Client::GET_FW_VER_RESPONSE emptyFwVer;
			return emptyFwVer;
		}
	}
}

void Configurator::ScanConfiguration()
{
	FuncEntryExit<void> fee(this, L"ScanConfiguration");
	ACE_Time_Value interval(5);
	gmsSubServiceReactor.schedule_timer(this, 0, interval, interval);

	try
	{
		m_fwVer = GetFwVersion();

		if (!m_SkuAndBrandScanned)
		{
			GetSkuAndBrand(m_platform, m_stateData_Amt);
			m_LME_exists = IsLMEExists();
			UNS_DEBUG(L"platform=0x%X FWCaps.Amt=%d LME_exists=%d\n" , m_platform, m_stateData_Amt, m_LME_exists);
		}
		m_SkuAndBrandScanned = true;

		ServicesBatchStartCommand batch;
		ServiceNamesList services;

		services.Read(NamesGroup::DUMMY_SERVICES);

		if(m_platform.Fields.ImageType != Intel::MEI_Client::MKHI_Client::ME_FULL_8MB)
		{
			services.Read(NamesGroup::SKU_1_5_GROUP);
		}
		else
		{
			if (!m_LME_exists)
			{
				services.Read(NamesGroup::SKU_5_NO_LME_GROUP);
			}
			else
			{
				services.Read(NamesGroup::SKU_5_GROUP);
			}

			switch (m_platform.Fields.Brand)
			{
				case Intel::MEI_Client::MKHI_Client::BrandAMT:
				case Intel::MEI_Client::MKHI_Client::BrandStdMng:
				case Intel::MEI_Client::MKHI_Client::BrandL3:
					{
						if (!m_stateData_Amt)// Manageability disabled in MEBx
							break;

						services.Read(NamesGroup::MANAGABILITY_GROUP);

					}
					break;
				case Intel::MEI_Client::MKHI_Client::BrandSBT:
				case Intel::MEI_Client::MKHI_Client::NoBrand:
				default:
					break;
			}
		}

		NamesList servicesNames;
		services.GetNames(servicesNames);
		theDependencyManager::instance()->FillAbsoluteDependencies(servicesNames);
		theLoadedServices::instance()->SetServicesToLoad(servicesNames);

		if(batch.Execute(servicesNames) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
			TaskCompleted();

		if(theLoadedServices::instance()->IsLoaded(LAST_SERVICE)) // in case all services are loaded, and we are trying to load them again (for example by getting driver load event), we must mark task completed
			TaskCompleted();

		gmsSubServiceReactor.cancel_timer(this);
	}
	catch (std::exception& e)
	{
		UNS_ERROR(L"Exception in EnvironmentScanning. %C\n", e.what());

		std::wstring err;
		if (!MEIEnabled(err))
		{
			m_scanningNum=0;
			UNS_ERROR("%W\n", err.c_str());
			GMSExternalLogger::instance().WarningLog(ACE_TEXT("LMS cannot connect to Intel(R) MEI driver"));
			UNS_DEBUG(L"MEI state: disabled\n");
			gmsSubServiceReactor.cancel_timer(this);//wait for MEI enable
			m_meiEnabled = false;
			TaskCompleted();
		}
		else
		{
			UNS_DEBUG(L"MEI state: enabled\n");
		}
	}
}

void Configurator::OnToggleService(const ACE_TString &service, bool val)
{
	FuncEntryExit<void> fee(this, L"OnToggleService");
	bool isLoaded = theLoadedServices::instance()->IsLoaded(service);
	if (val == isLoaded)
	{
		TaskCompleted();
		return;
	}

	m_onToggleService = true;
	ServiceNamesList services;
	services.AddName(service);
	if(val) //start the service
	{
		theLoadedServices::instance()->AddServiceToLoad(service);
		ServicesBatchStartCommand	batchStartCommand;
		if(batchStartCommand.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
		{
			TaskCompleted();
		}
	}
	else //stop the service
	{
		//Save the service name (to enable re-adding of dummy services dependency)
		m_toggeledService = service;
		//Remove the dependency of dummy subservices (to prevent removing of "last" services, bug #214992)
		theDependencyManager::instance()->RemoveDummyDependencies(service);

		theLoadedServices::instance()->RemoveServiceToLoad(service);
		ServicesBatchStopCommand	batchStopCommand;
		if(batchStopCommand.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
			TaskCompleted();
	}
}

void Configurator::ChangeServiceState(ACE_TString &serviceName, SERVICE_STATUS_TYPE status)
{
	ServiceNamesList services;
	FuncEntryExit<void> fee(this, L"ChangeServiceState");

	UNS_DEBUG(L"ChangeServiceState: %d\n", status);
	switch (status)
	{
		// The unloading of service and all the ones that depends on it was finished.
		case SERVICE_STATUS_TYPE::UNLOADCOMPLETE:
			FiniAceService(serviceName);
			//Refreshing the waiting list of services that might have been waiting to the service
			if(theAsyncActivationManager::instance()->RefreshOnUnload(services))
			{
				//stopping all the services that were in waiting list.
				ServicesBatchStopCommand command;
				if(command.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
					TaskCompleted();
			}
			else if(serviceName.compare(FIRST_SERVICE) == 0)
			{
				TaskCompleted();
			}
			break;
		// Loading the service and the ones it depends on was completed.
		case SERVICE_STATUS_TYPE::LOADCOMPLETE:
			theLoadedServices::instance()->AddService(serviceName);
			//Raising MEI Enabled event.
			if(m_gotMeiEnabled && (serviceName.compare(STATUS_EVENT_HANDLER) == 0))
			{
				m_gotMeiEnabled = false;
				sendAlertIndicationMessage(CATEGORY_UNS, EVENT_SERVICE_HECI_ENABLE, ACE_TEXT("MEI driver enabled"));
			}

			//Refreshing the waiting list of services that might have been waiting for the service to load
			if (theAsyncActivationManager::instance()->RefreshOnLoad(services))
			{
				//starting all the services that were in waiting list.
				ServicesBatchStartCommand command;
				if(command.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
					TaskCompleted();
			}
			else if(serviceName.compare(LAST_SERVICE) == 0 || serviceName.compare(AMT_ENABLE_LAST_SERVICE) == 0 || serviceName.compare(WAITING_FOR_PFW_LAST_SERVICE) == 0)
			{
				TaskCompleted();
			}
			break;
		// Suspending the service and the ones that depended on it was finished
		case SERVICE_STATUS_TYPE::SUSPENDCOMPLETE:
			theLoadedServices::instance()->SetActive(serviceName, false);
			CompleteSuspendAceService(serviceName);
			//Refreshing the waiting list of services that might have been waiting for the service to suspend
			if (theAsyncActivationManager::instance()->RefreshOnSuspend(services))
			{
				// Suspending all the services that were in waiting list.
				ServicesBatchSuspendCommand command;
				if(command.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
					TaskCompleted();
			}
			else if(serviceName.compare(FIRST_SERVICE) == 0)
			{
				TaskCompleted();
			}
			break;
		// Resuming the service and the ones that depended on it was finished
		case SERVICE_STATUS_TYPE::RESUMECOMPLETE:
			theLoadedServices::instance()->SetActive(serviceName);
			//Refreshing the waiting list of services that might have been waiting for the service to resume
			if (theAsyncActivationManager::instance()->RefreshOnResume(services))
			{
				// Resuming all the services that were in waiting list.
				ServicesBatchResumeCommand command;
				if(command.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
					TaskCompleted();
			}
			else if(serviceName.compare(LAST_SERVICE) == 0)
			{
				sendAlertIndicationMessage(CATEGORY_UNS, EVENT_SERVICE_RESUME, ACE_TEXT("Local Management Service resumed."));
				TaskCompleted();
			}
			break;
		default:
			UNS_ERROR(L"Invalid Service State\n");
	}

	if(m_onToggleService)
	{
		TaskCompleted();
	}
}

int Configurator::UpdateConfiguration(const ChangeConfiguration *conf)
{
	FuncEntryExit<void> fee(this, L"UpdateConfiguration");
	switch(conf->type)
	{
		case CONFIGURATION_TYPE::IP_SYNC_CONF:
			UNS_DEBUG(L"Got Static IP Status: %d\n", conf->value);
			OnToggleService(GMS_SHAREDSTATICIPSERVICE, (bool) conf->value);
			break;
		case CONFIGURATION_TYPE::WIFI_PROFILE_SYNC_CONF:
			UNS_DEBUG(L"Got WiFi Profile Sync Status: %d\n",  conf->value);
#ifdef WIN32
			OnToggleService(GMS_WIFIPROFILESYNCSERVICE, conf->value != 0);
#else
			TaskCompleted();
#endif // WIN32
			break;
		case CONFIGURATION_TYPE::TIME_SYNC_CONF: //Handles the changes in the LocalTimeSyncEnable field in the FW
			UNS_DEBUG(L"Got Time Sync Status: %d\n",  conf->value);
			//Starts or stops the service according to the configuration change
			OnToggleService(GMS_TIMESYNCSERVICE, (bool) conf->value);
			break;
		case CONFIGURATION_TYPE::AMT_ENABLE_CONF:
			{
				UNS_DEBUG(L"Got AMT Status: %d\n", conf->value);

				if(conf->value != 0)
				{
					ServiceNamesList services;
					services.Read(NamesGroup::MANAGABILITY_GROUP);
					services.AddName(AMT_ENABLE_LAST_SERVICE);

					NamesList svc;
					services.GetNames(svc);
					NamesList::const_iterator endIt = svc.end();
					for(NamesList::const_iterator it = svc.begin(); it != endIt; ++it)
						theLoadedServices::instance()->AddServiceToLoad(*it);

					ServicesBatchStartCommand batch;
					if(batch.Execute(services) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
						TaskCompleted();
				}
				else
				{
					TaskCompleted();
				}
				break;
			}
		case CONFIGURATION_TYPE::AMT_PROVISION_CONF:
			UNS_DEBUG(L"Got AMT Provision Status: %d\n", conf->value);
#ifndef WIN32
			OnToggleService(GMS_WATCHDOGSERVICE, conf->value == Intel::MEI_Client::AMTHI_Client::PROVISIONING_STATE_POST);
#else
			TaskCompleted();
#endif // !WIN32
			break;
		case CONFIGURATION_TYPE::PFW_ENABLE_CONF:
		{
			UNS_DEBUG(L"Got Port Forwarding Status: %d\n", conf->value);

			if (conf->value != 0)
			{
				NamesList servicesNames;
				theLoadedServices::instance()->GetAllWaitingForPfwServices(servicesNames);
				if (servicesNames.empty())
				{
					TaskCompleted();
					break;
				}

				// Before adding the PFW_LAST_SERVICE to servicesNames, Make sure it is stopped.
				// As if it is "running" already, its "start" won't be called and therefore TaskCompleted will not be called.
				if (theLoadedServices::instance()->IsLoaded(WAITING_FOR_PFW_LAST_SERVICE))
				{
					// brutally killing, not using StopAceService that may fail.
					FiniAceService(WAITING_FOR_PFW_LAST_SERVICE);
				}
				servicesNames.push_back(WAITING_FOR_PFW_LAST_SERVICE); //When it will "start" - TaskCompleted() will be called

				NamesList::const_iterator endIt = servicesNames.end();
				for (NamesList::const_iterator it = servicesNames.begin(); it != endIt; ++it)
				{
					theLoadedServices::instance()->AddServiceToLoad(*it);
				}

				ServicesBatchStartCommand batch;
				if (batch.Execute(servicesNames) != ServicesBatchCommand::ExecuteCommandResult::SUCCESS)
				{
					UNS_ERROR(L"Starting the services that waited for Port forwarding to start - Failed.\n");
					TaskCompleted();
				}

				theLoadedServices::instance()->ClearServicesToWaitForPfw();
			}
			else
			{
				TaskCompleted();
			}
			break;
		}
		default:
			UNS_ERROR(L"Configurator::Invalid Message %d\n", conf->type);
			return -1;
	}
	return 0;
}

void Configurator::FiniAceService(const ACE_TString &serviceName)
{
	FuncEntryExit<void> fee(this, L"FiniAceService");
	UNS_DEBUG(L"%s\n", serviceName.c_str());
	if (!theLoadedServices::instance()->IsLoaded(serviceName))
	{
		UNS_ERROR(L"trying to stop not running service\n");
		return;
	}

	m_mainService->StopAceService(serviceName);
	theLoadedServices::instance()->RemoveService(serviceName);

	NamesList services;
	theLoadedServices::instance()->GetAllLoadedServices(services);

	if(services.empty())
	{
		UNS_DEBUG(L"LAST ONE\n");
		theLoadedServices::instance()->ClearServicesToLoad();

		if (m_needToStop)
		{
			m_mainService->SetStop();
		}
	}
}

bool Configurator::CompleteSuspendAceService(const ACE_TString &serviceName)
{
	FuncEntryExit<void> fee(this, L"CompleteSuspendAceService");
	bool ret = m_mainService->SuspendAceService(serviceName);
	UNS_DEBUG(L"COMPLETING SUSPEND for %s\n", serviceName.c_str());
	NamesList services;
	theLoadedServices::instance()->GetAllActiveServices(services);
	if (services.empty())
	{
		UNS_DEBUG(L"LAST ONE TO SUSPEND\n");
		m_mainService->SetSuspend();
	}

	return ret;
}

void Configurator::DeviceEventRequested(uint32_t dwEventType, bool wasOnOurGUID)
{
	FuncEntryExit<void> fee(this, L"DeviceEventRequested");
	MessageBlockPtr mbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
	MessageBlockPtr mbEventPtr(new ACE_Message_Block(), deleteMessageBlockPtr);

	UNS_DEBUG(L"Event %d\n", dwEventType);

	switch(dwEventType)
	{
#ifdef WIN32
		case DBT_DEVICEQUERYREMOVE:
			TaskCompleted();
			break;
		case DBT_DEVICEREMOVEPENDING:
			TaskCompleted();
			break;
		case DBT_DEVICEQUERYREMOVEFAILED:
			mbEventPtr->data_block(new ACE_Data_Block());
			mbEventPtr->msg_type(MB_MEI_DISABLE_FAILED);
			m_mainService->sendMessage(GMS_PORTFORWARDINGSERVICE,mbEventPtr);
			TaskCompleted();
			break;
		case DBT_DEVICEARRIVAL:
			if (wasOnOurGUID)
			{
				UNS_DEBUG(L"LMS connected to Intel(R) MEI driver\n");
				GMSExternalLogger::instance().DebugLog(ACE_TEXT("LMS connected to Intel(R) MEI driver"));
				m_gotMeiEnabled = true;
				m_meiEnabled = true;
				ScanConfiguration();
			}
			break;
		case DBT_DEVICEREMOVECOMPLETE:
			if (wasOnOurGUID)
			{
				UNS_DEBUG(L"LMS lost connection to Intel(R) MEI driver\n");
				GMSExternalLogger::instance().WarningLog(ACE_TEXT("LMS lost connection to Intel(R) MEI driver"));
				m_meiEnabled = false;

				mbEventPtr->data_block(new GMS_AlertIndication(CATEGORY_UNS,EVENT_SERVICE_HECI_DISABLE,getDateTime(),ACTIVE_MESSAGEID, ACE_TEXT("MEI driver disabled")));
				mbEventPtr->msg_type(MB_PUBLISH_EVENT);
				mbEventPtr->msg_priority(6);//priority higher than stop service
				m_mainService->sendMessage(EVENT_MANAGER,mbEventPtr);

				StopAllServices(false);
			}
			break;
#endif // WIN32
		default:
			TaskCompleted();
	}
}


void Configurator::CancelDeferredResumeTimer()
{
	if (deferredResumeTimerId_ == -1)
		return;

	gmsSubServiceReactor.cancel_timer(deferredResumeTimerId_);
	deferredResumeTimerId_ = -1;
	return;
}

void Configurator::ExecuteTask(MessageBlockPtr& mbPtr)
{
	FuncEntryExit<void> fee(this, L"ExecuteTask");

	int type=mbPtr->msg_type();
	if (m_serviceIsClosed || m_needToStop)
	{
		UNS_DEBUG(L"We already closed, come back tomorrow. %d\n", type);
		if (!m_inProcess) //otherwise, the TaskCompleted refers to the task that is in process, instead of this new coming task.
		{
			TaskCompleted();
		}
		return;
	}

	if(!m_inProcess)
	{
		UNS_DEBUG(L"Message type %d process started\n", type);


		m_inProcess = true;
		m_inProcessType = type;
		switch(type)
		{
			case MB_DEVICE_EVENT:
				{
					DeviceEventDataBlock *devEvent = dynamic_cast<DeviceEventDataBlock*>(mbPtr->data_block());
					if (devEvent != nullptr)
					{
						DeviceEventRequested(devEvent->eventType, devEvent->wasOnOurGuid);
					}
					else
					{
						UNS_ERROR(L"Invalid data block.\n");
					}
				}break;
				case MB_CONFIGURATION_CHANGE:
				{
					UNS_DEBUG(L"got ongoing event\n");
					ChangeConfiguration *event = dynamic_cast<ChangeConfiguration*>(mbPtr->data_block());
					if (event != nullptr)
					{
						UpdateConfiguration(event);
					}
					else
					{
						UNS_ERROR(L"Invalid data block.\n");
					}
				}break;
			case MB_CONFIGURATION_START:
				{
					UNS_DEBUG(L"got start event\n");
					ScanConfiguration();
				}break;
			case MB_CONFIGURATION_STOP:
				{
					UNS_DEBUG(L"got stop event\n");
					CancelDeferredResumeTimer();
					StopAllServices();
				}break;
			case MB_WTS_SESSION_UNLOCK:
				UNS_DEBUG(L"got unlock event\n");

				if (m_fwVer.FTMajor == 0) { //not initialized  yet
					m_fwVer = GetFwVersion();
				}

				if (m_fwVer.FTMajor < 12) //else - do nothing. the ResumeAllServices() was called by MB_CONFIGURATION_RESUME
				{
					if (deferredResumeTimerId_ != -1 &&  gmsSubServiceReactor.cancel_timer(deferredResumeTimerId_)) // login before deferredResumeTimerId_ is timed-out
					{
						deferredResumeTimerId_ = -1;
						ResumeAllServices();
					}
				}

				TaskCompleted();
				break;
			case MB_DEFERRED_RESUME: // deferredResumeTimerId_ is timed-out (before login)
				UNS_DEBUG(L"deferred resume event\n");
				ResumeAllServices();
				TaskCompleted();
				break;
			case MB_CONFIGURATION_RESUME:
				{
					UNS_DEBUG(L"got resume event\n");

					if (m_fwVer.FTMajor == 0) { //not initialized  yet
						m_fwVer = GetFwVersion();
					}
					CancelDeferredResumeTimer();

					//On ME12 and later, there is no need in the WA of deferred resume.
					if (m_fwVer.FTMajor >= 12 || PasswordOnWakeupDisabled())
					{
						//doesn't set up time so MB_WTS_SESSION_UNLOCK will NOT call ResumeAllServices latter
						ResumeAllServices();
					}
					else
					{
						// LMS resume flow will not happen immediately
						// It will happen after some timeout

						// Reason: Calling ResumeAllServices causes to all of LMS component refresh their state
						// resulting in LOT of communication between LMS and FW
						// However there are other process (such MFA) which also want to run flows on Resume against FW and
						// These processes are very sensitive to any delay in the communications.
						// So deferring LMS resume for some period of time event solves that problem
						deferredResumeTimerId_ = gmsSubServiceReactor.schedule_timer(this, &deferredResumeTimerId_, ACE_Time_Value(90), ACE_Time_Value::zero); // will trigger MB_DEFERRED_RESUME event (when timeout)
					}

					TaskCompleted();
				}break;
			case MB_CONFIGURATION_SUSPEND:
				{
					UNS_DEBUG(L"got suspend event\n");
					CancelDeferredResumeTimer();
					SuspendAllServices();
					TaskCompleted();
				}break;
			case MB_PORT_FORWARDING_STARTED:
				{
					UNS_DEBUG(L"got PORT_FORWARDING_STARTED event\n");

					PortForwardingStartedBlock* pfwStartedMsg = dynamic_cast<PortForwardingStartedBlock*> (mbPtr->data_block());
					if (pfwStartedMsg == NULL)
					{
						UNS_ERROR(L"Invalid Port Forwarding Started Message\n");
						TaskCompleted();
						return;
					}
					m_mainService->SetPortForwardingPort(pfwStartedMsg->m_portForwardingPort);

					sendAlertIndicationMessage(CATEGORY_UNS, EVENT_PORT_FORWARDING_SERVICE_AVAILABLE, ACE_TEXT("Port Forwarding Service started"));

					MessageBlockPtr pfwPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
					pfwPtr->data_block(new ChangeConfiguration(CONFIGURATION_TYPE::PFW_ENABLE_CONF, 1));
					pfwPtr->msg_type(MB_CONFIGURATION_CHANGE);
					GmsService::putq_timeout(this, name(), pfwPtr);

					TaskCompleted();
				}break;
			case MB_PORT_FORWARDING_STOPPED:
				{
					UNS_DEBUG(L"got PORT_FORWARDING_STOPPED event\n");

					PortForwardingStoppedBlock* pfwStoppedMsg = dynamic_cast<PortForwardingStoppedBlock*> (mbPtr->data_block());
					if (pfwStoppedMsg == NULL)
					{
						UNS_ERROR(L"Invalid Port Forwarding Stopped Message\n");
						TaskCompleted();
						return;
					}
					bool publishFailure = pfwStoppedMsg->m_publishFailure;
					UNS_DEBUG(L"Publish Failure: %d\n", publishFailure);

					m_mainService->SetPortForwardingPort(0);

					if (publishFailure) {
						sendAlertIndicationMessage(CATEGORY_UNS, EVENT_PORT_FORWARDING_SERVICE_UNAVAILABLE, ACE_TEXT("Port Forwarding Service failed"));
					}

					TaskCompleted();
				}break;
			default:
				TaskCompleted();
		}
	}
	else
	{
		MessageBlockPtr taskMbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
		switch(type) //For messages with special DataBlock
		{
			case MB_DEVICE_EVENT:
				taskMbPtr->data_block(new DeviceEventDataBlock(((DeviceEventDataBlock*)mbPtr->data_block())->eventType,
					((DeviceEventDataBlock*)mbPtr->data_block())->wasOnOurGuid));
				break;
			case MB_CONFIGURATION_CHANGE:
				taskMbPtr->data_block(new ChangeConfiguration(((ChangeConfiguration*)mbPtr->data_block())->type,
					((ChangeConfiguration*)mbPtr->data_block())->value));
				break;
			case MB_PORT_FORWARDING_STOPPED:
				taskMbPtr->data_block(new PortForwardingStoppedBlock(((PortForwardingStoppedBlock*)mbPtr->data_block())->m_publishFailure));
				break;
			case MB_PORT_FORWARDING_STARTED:
				taskMbPtr->data_block(new PortForwardingStartedBlock(((PortForwardingStartedBlock*)mbPtr->data_block())->m_portForwardingPort));
			break;
			default:
				taskMbPtr->data_block(new ACE_Data_Block());
		}
		taskMbPtr->msg_type(type);
		m_nextTasks.push(taskMbPtr);
		UNS_DEBUG(L"Message type %d in process, defer %d\n", m_inProcessType, type);
	}
}

void Configurator::TaskCompleted()
{
	FuncEntryExit<void> fee(this, L"TaskCompleted");

	UNS_DEBUG(L"Message type %d scheduled to complete\n", m_inProcessType);

	MessageBlockPtr mbPtr(new ACE_Message_Block(), deleteMessageBlockPtr);
	mbPtr->data_block(new ACE_Data_Block());
	mbPtr->msg_type(MB_TASK_COMPLETED);
	GmsService::putq_timeout(this, name(), mbPtr);
}

LMS_SUBSERVICE_DEFINE(CONFIGURATOR, Configurator)
