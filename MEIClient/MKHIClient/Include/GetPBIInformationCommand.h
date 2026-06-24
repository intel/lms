/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Intel Corporation
 */
 /*++

 @file: GetPBIInformationCommand.h

 --*/

#ifndef __GET_PBI_INFORMATION_COMMAND_H__
#define __GET_PBI_INFORMATION_COMMAND_H__

#include <string>
#include <array>
#include "MEIparser.h"
#include "MKHICommand.h"

namespace Intel
{
	namespace MEI_Client
	{
		namespace MKHI_Client
		{
			struct GET_PBI_INFORMATION_RESPONSE
			{
				GET_PBI_INFORMATION_RESPONSE() : Feature_Map_Revision{}, Reserved{} {}

				static constexpr size_t PBI_STRING_SIZE = 64;
				static constexpr size_t PBI_REVISION_SIZE = 4;
				static constexpr size_t PBI_RESERVED_SIZE = 8;

				std::string Qualified_PBI_String;
				std::array<uint16_t, PBI_REVISION_SIZE> Feature_Map_Revision;
				std::array<uint32_t, PBI_RESERVED_SIZE> Reserved;

				void parse(std::vector<uint8_t>::const_iterator& itr, const std::vector<uint8_t>::const_iterator& end)
				{
					Intel::MEI_Client::parseString(Qualified_PBI_String, PBI_STRING_SIZE, itr, end);
					Intel::MEI_Client::parseArray(Feature_Map_Revision.data(), PBI_REVISION_SIZE, itr, end);
					Intel::MEI_Client::parseArray(Reserved.data(), PBI_RESERVED_SIZE, itr, end);
				}
			};

			class GetPBIInformationRequest : public MKHICommandRequest
			{
			public:
				GetPBIInformationRequest() : MKHICommandRequest(REQUEST_COMMAND_NUMBER, MKHI_GEN_GROUP_ID) {}
				virtual ~GetPBIInformationRequest() {}

			private:
				static const uint8_t REQUEST_COMMAND_NUMBER = 0x2A;

				virtual uint32_t requestDataSize()
				{
					return sizeof(uint32_t);
				}
				virtual std::vector<uint8_t> SerializeData()
				{
					std::vector<uint8_t> output(sizeof(uint32_t)); /* zero-initialized */
					return output;
				}
			};

			class GetPBIInformationCommand : public MKHICommand
			{
			public:

				GetPBIInformationCommand()
				{
					m_request = std::make_shared<GetPBIInformationRequest>();
					Transact();
				}
				virtual ~GetPBIInformationCommand() {}

				GET_PBI_INFORMATION_RESPONSE getResponse() { return m_response.getResponse(); }

			private:
				virtual void parseResponse(const std::vector<uint8_t>& buffer)
				{
					m_response = MKHICommandResponse<GET_PBI_INFORMATION_RESPONSE>(buffer, RESPONSE_COMMAND_NUMBER, MKHI_GEN_GROUP_ID);
				}

				MKHICommandResponse<GET_PBI_INFORMATION_RESPONSE> m_response;

				static const uint8_t RESPONSE_COMMAND_NUMBER = 0x2A;
			};

		} // namespace MKHI_Client
	} // namespace MEI_Client
} // namespace Intel

#endif //__GET_PBI_INFORMATION_COMMAND_H__
