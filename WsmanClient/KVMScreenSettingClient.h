/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2009-2026 Intel Corporation
 */
/*++

@file: KVMScreenSettingClient.h

--*/

#ifndef  _KVM_SCREEN_SETTING_CLIENT_H
#define  _KVM_SCREEN_SETTING_CLIENT_H

#include "IPS_ScreenSettingData.h"
#include "BaseWSManClient.h"

class KVMScreenSettingClient : public BaseWSManClient
{
public:
	static const unsigned int MAX_DISPLAY_NUMBER = 4;

	KVMScreenSettingClient(unsigned int port);
	virtual ~KVMScreenSettingClient();

	struct ScreenSettings
	{
		bool isActive;
		int UpperLeftX, UpperLeftY;
		unsigned int ResolutionX, ResolutionY;
		unsigned int Pipe;
	};

	struct ExtendedDisplayParameters
	{
		ScreenSettings screenSettings[MAX_DISPLAY_NUMBER];
	};

	/*Actual soap actions!*/
	
	bool updateScreenSettings(const ExtendedDisplayParameters &displaySettings, unsigned short numOfDisplays);
	
private:
	bool Init(bool forceGet = false);
	bool m_isInit;

	LOCK_BEFORE;
	Intel::Manageability::Cim::Typed::IPS_ScreenSettingData m_service;
	UNLOCK_AFTER;
};

#endif // _KVM_SCREEN_SETTING_CLIENT_H