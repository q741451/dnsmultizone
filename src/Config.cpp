#include "stdafx.h"

Config gConfig;

Config::Config()
{
	Reset();
}

bool Config::Init(int argc, char *argv[])
{
	int ch;

	while ((ch = getopt(argc, argv, "b:l:c:p:v")) != -1)
	{
		switch (ch)
		{
		case 'b':
			if (atoi(optarg) != 0)
				m_bIsBackMode = true;
			else
				m_bIsBackMode = false;
			break;
		case 'l':
			if (optarg)
				m_sFileLog = optarg;
			break;
		case 'c':
			if (optarg)
				m_sFileConfig = optarg;
			break;
		case 'p':
		{
			char *pEnd = NULL;
			long lPort = strtol(optarg, &pEnd, 10);

			if (*optarg == '\0' || *pEnd != '\0' || lPort <= 0 || lPort > 65535)
			{
				SLOG_Error("Invalid port: %s", optarg);
				return false;
			}
			m_nPortOverride = (int)lPort;
			break;
		}
		case 'v':
			SLog::SetDebug(true);
			break;
		case '?':
			SLOG_Error("Unknown option: %c", (char)optopt);
			break;
		}
	}

	return true;
}

void Config::Reset()
{
	m_bIsBackMode = false;
	m_sFileConfig = "DNSMZConfig.json";
	m_nPortOverride = 0;
	memset(&m_ssBindAddress, 0, sizeof(m_ssBindAddress));
	m_slBindAddressLen = 0;
}

// 读配置文件，再用命令行覆盖全局项
bool Config::LoadConfig()
{
	struct sockaddr_in *psa4 = (struct sockaddr_in*)&m_ssBindAddress;
	struct sockaddr_in6 *psa6 = (struct sockaddr_in6*)&m_ssBindAddress;

	if (LoadConfigJson() != true)
		return false;

	if (m_nPortOverride != 0)
	{
		m_uServerPort = (unsigned short)m_nPortOverride;
		if (m_ssBindAddress.ss_family == AF_INET6)
			psa6->sin6_port = htons(m_uServerPort);
		else
			psa4->sin_port = htons(m_uServerPort);
	}

	return true;
}

static bool ZoneInfoCompare(const std::shared_ptr<ZoneInfo> &a, const std::shared_ptr<ZoneInfo> &b)
{
	return a->m_nPriority < b->m_nPriority;
}

static bool ParseSoMark(const cJSON *cjMark, unsigned int *puMark)
{
	if (cjMark == NULL)
	{
		*puMark = 0;
		return true;
	}
	if (cJSON_IsNumber(cjMark))
	{
		double d = cjMark->valuedouble;
		if (d < 0 || d > (double)UINT32_MAX || (double)(unsigned int)d != d)
			return false;
		*puMark = (unsigned int)d;
		return true;
	}
	if (cJSON_IsString(cjMark))
	{
		const char *s = cjMark->valuestring;
		char *pEnd = NULL;
		unsigned long v = 0;

		if (s[0] < '0' || s[0] > '9')
			return false;
		errno = 0;
		v = strtoul(s, &pEnd, 0);
		if (*pEnd != '\0' || errno == ERANGE || v > UINT32_MAX)
			return false;
		*puMark = (unsigned int)v;
		return true;
	}
	return false;
}

bool Config::LoadConfigJson()
{
	bool ret = false;
	std::string sJson;
	cJSON *cjMonitor = NULL;
	cJSON *cjZones = NULL;
	cJSON *cjZone = NULL;


	if (Util::GetBinByFile(m_sFileConfig.c_str(), sJson) != true)
		goto end;

	if ((cjMonitor = cJSON_Parse(sJson.c_str())) == NULL)
		goto end;

	{
		cJSON *cjLocalIP = cJSON_GetObjectItemCaseSensitive(cjMonitor, "bindIP");
		cJSON *cjLocalPort = cJSON_GetObjectItemCaseSensitive(cjMonitor, "serverPort");

		if (!cJSON_IsString(cjLocalIP) || !cJSON_IsNumber(cjLocalPort) ||
			cjLocalPort->valueint <= 0 || cjLocalPort->valueint > 65535)
			goto end;

		m_uServerPort = (unsigned short)cjLocalPort->valueint;

		// bindIP 填 v6 地址(含 ::)时监听 socket 走双栈，同时收 IPv4
		memset(&m_ssBindAddress, 0, sizeof(m_ssBindAddress));
		if (strchr(cjLocalIP->valuestring, ':') != NULL)
		{
			struct sockaddr_in6 *psa6 = (struct sockaddr_in6*)&m_ssBindAddress;

			if (inet_pton(AF_INET6, cjLocalIP->valuestring, &psa6->sin6_addr) <= 0)
				goto end;
			psa6->sin6_family = AF_INET6;
			psa6->sin6_port = htons(m_uServerPort);
			m_slBindAddressLen = sizeof(struct sockaddr_in6);
		}
		else
		{
			struct sockaddr_in *psa4 = (struct sockaddr_in*)&m_ssBindAddress;

			if (inet_pton(AF_INET, cjLocalIP->valuestring, &psa4->sin_addr) <= 0)
				goto end;
			psa4->sin_family = AF_INET;
			psa4->sin_port = htons(m_uServerPort);
			m_slBindAddressLen = sizeof(struct sockaddr_in);
		}
	}

	cjZones = cJSON_GetObjectItemCaseSensitive(cjMonitor, "zoneList");
	cJSON_ArrayForEach(cjZone, cjZones)
	{
		cJSON *cjName = cJSON_GetObjectItemCaseSensitive(cjZone, "name");
		cJSON *cjEnable = cJSON_GetObjectItemCaseSensitive(cjZone, "enable");
		cJSON *cjPriority = cJSON_GetObjectItemCaseSensitive(cjZone, "priority");
		cJSON* cjResolvFile = cJSON_GetObjectItemCaseSensitive(cjZone, "resolvFile");
		cJSON *cjDNSIP = cJSON_GetObjectItemCaseSensitive(cjZone, "dnsIP");
		cJSON *cjDNSPort = cJSON_GetObjectItemCaseSensitive(cjZone, "dnsPort");
		cJSON *cjDenyNX = cJSON_GetObjectItemCaseSensitive(cjZone, "denyNXDomain");
		cJSON *cjDropIPv4 = cJSON_GetObjectItemCaseSensitive(cjZone, "dropIPv4");
		cJSON *cjDropIPv6 = cJSON_GetObjectItemCaseSensitive(cjZone, "dropIPv6");
		cJSON *cjProtocol = cJSON_GetObjectItemCaseSensitive(cjZone, "protocol");
		cJSON *cjSoMark = cJSON_GetObjectItemCaseSensitive(cjZone, "soMark");
		cJSON *cjIPs = cJSON_GetObjectItemCaseSensitive(cjZone, "ipList");
		cJSON *cjIP = NULL;

		std::shared_ptr<ZoneInfo> spZoneInfo;

		if (!cJSON_IsString(cjResolvFile) && !cJSON_IsString(cjDNSIP))
			goto end;

		if (!cJSON_IsString(cjName) || !cJSON_IsBool(cjEnable) || !cJSON_IsNumber(cjPriority) || !cJSON_IsNumber(cjDNSPort) || !cJSON_IsArray(cjIPs))
			goto end;

		if(!cJSON_IsTrue(cjEnable))
			continue;

		spZoneInfo = std::make_shared<ZoneInfo>();

		spZoneInfo->m_sName = cjName->valuestring;
		spZoneInfo->m_nPriority = cjPriority->valueint;
		
		if (cJSON_IsString(cjResolvFile))
		{
			spZoneInfo->m_rcfResolvConf.m_sResolvConfFile = cjResolvFile->valuestring;

			// 有文件，不读DNS
		}
		else
		{
			// 没文件，没dns直接给失败
			if (cJSON_IsString(cjDNSIP) && spZoneInfo->SetDNSAddrFromString(cjDNSIP->valuestring) != true)
				goto end;

			spZoneInfo->m_bIsDNSAddrOK = true;
		}

		if (cjDNSPort->valueint <= 0 || cjDNSPort->valueint > 65535)
		{
			SLOG_Error("zone %s: invalid dnsPort %d", cjName->valuestring, cjDNSPort->valueint);
			goto end;
		}
		spZoneInfo->m_nDNSPort = (unsigned short)cjDNSPort->valueint;
		spZoneInfo->SetDNSPort(spZoneInfo->m_nDNSPort);

		// 可选项，缺省为 false
		if (cJSON_IsBool(cjDenyNX))
			spZoneInfo->m_bIsDenyNXDomain = cJSON_IsTrue(cjDenyNX) ? true : false;

		if (cJSON_IsBool(cjDropIPv4))
			spZoneInfo->m_bIsDropIPv4 = cJSON_IsTrue(cjDropIPv4) ? true : false;
		if (cJSON_IsBool(cjDropIPv6))
			spZoneInfo->m_bIsDropIPv6 = cJSON_IsTrue(cjDropIPv6) ? true : false;
		if (cjProtocol != NULL)
		{
			if (!cJSON_IsString(cjProtocol))
			{
				SLOG_Error("zone %s: invalid protocol", cjName->valuestring);
				goto end;
			}
			if (strcmp(cjProtocol->valuestring, "tcp") == 0)
				spZoneInfo->m_bIsTCP = true;
			else if (strcmp(cjProtocol->valuestring, "udp") == 0)
				spZoneInfo->m_bIsTCP = false;
			else
			{
				SLOG_Error("zone %s: unknown protocol %s", cjName->valuestring, cjProtocol->valuestring);
				goto end;
			}
		}
		if (ParseSoMark(cjSoMark, &spZoneInfo->m_uSoMark) != true)
		{
			SLOG_Error("zone %s: invalid soMark", cjName->valuestring);
			goto end;
		}
		
		cJSON_ArrayForEach(cjIP, cjIPs)
		{
			cJSON *cjIPEnable = cJSON_GetObjectItemCaseSensitive(cjIP, "enable");
			cJSON* cjDeny = cJSON_GetObjectItemCaseSensitive(cjIP, "deny");
			cJSON *cjIPIsInverse = cJSON_GetObjectItemCaseSensitive(cjIP, "inverseIPList");
			cJSON *cjIPFile = cJSON_GetObjectItemCaseSensitive(cjIP, "file");
			cJSON *cjFamily = cJSON_GetObjectItemCaseSensitive(cjIP, "family");

			std::shared_ptr<IPInfo> spIPInfo;

			if (!cJSON_IsBool(cjIPEnable) || !cJSON_IsBool(cjIPIsInverse)  || !cJSON_IsString(cjIPFile))
				goto end;

			if (!cJSON_IsNumber(cjFamily) || (cjFamily->valueint != 4 && cjFamily->valueint != 6))
			{
				SLOG_Error("zone %s: ipList %s needs family 4 or 6", cjName->valuestring, cjIPFile->valuestring);
				goto end;
			}

			if (!cJSON_IsTrue(cjIPEnable))
				continue;

			spIPInfo = std::make_shared<IPInfo>();

			spIPInfo->m_bIsInverseIPList = cJSON_IsTrue(cjIPIsInverse) ? true : false;
			if (cJSON_IsBool(cjDeny))
				spIPInfo->m_bIsDeny = cJSON_IsTrue(cjDeny) ? true : false;
			spIPInfo->m_sFileName = cjIPFile->valuestring;
			spIPInfo->m_nFamily = cjFamily->valueint;

			if (spIPInfo->LoadFile() != true)
			{
				SLOG_Error("Load ipList %s failed", spIPInfo->m_sFileName.c_str());
				goto end;
			}

			if (spIPInfo->m_nFamily == 4)
				spZoneInfo->m_bHasV4 = true;
			else
				spZoneInfo->m_bHasV6 = true;
			spZoneInfo->m_siIPInfos.push_back(spIPInfo);
		}

		m_vsZoneInfos.push_back(spZoneInfo);
	}

	if (m_vsZoneInfos.empty())
	{
		SLOG_Error("No enabled zone in config");
		goto end;
	}

	// priority 相同的是同级组，组内保留书写顺序（判不出先后时按它）
	stable_sort(m_vsZoneInfos.begin(), m_vsZoneInfos.end(), ZoneInfoCompare);

	ret = true;
end:
	if (cjMonitor) cJSON_Delete(cjMonitor);
	return ret;
}

bool Config::CheckIsMatch(unsigned int nIndex, unsigned int nIP)
{
	return m_vsZoneInfos[nIndex]->CheckIsMatch(nIP);
}

bool Config::CheckIsMatch(unsigned int nIndex, const unsigned char *cIP)
{
	return m_vsZoneInfos[nIndex]->CheckIsMatch(cIP);
}

bool Config::IsDenyNXDomain(unsigned int nIndex)
{
	return m_vsZoneInfos[nIndex]->m_bIsDenyNXDomain;
}

bool Config::IsDropIPv4(unsigned int nIndex)
{
	return m_vsZoneInfos[nIndex]->m_bIsDropIPv4;
}

bool Config::IsDropIPv6(unsigned int nIndex)
{
	return m_vsZoneInfos[nIndex]->m_bIsDropIPv6;
}

void Config::RefreshResolvConf()
{
	std::vector<std::shared_ptr<ZoneInfo>>::iterator iter;
	std::shared_ptr<ZoneInfo> spZoneInfo;

	for (iter = m_vsZoneInfos.begin(); iter != m_vsZoneInfos.end(); ++iter)
	{
		ZoneInfo ziNew;

		spZoneInfo = (*iter);
		if (spZoneInfo->m_rcfResolvConf.m_sResolvConfFile.size() == 0)
			continue;

		ziNew.m_rcfResolvConf.m_sResolvConfFile = spZoneInfo->m_rcfResolvConf.m_sResolvConfFile;
		ziNew.m_nDNSPort = spZoneInfo->m_nDNSPort;

		// 只在启动和 inotify 命中时调用，直接重读内容而不靠秒级 mtime 跳过，
		// 避免同秒连续写入丢失更新，或读失败后把全零地址误标为可用
		if (ReloadResolvConf(ziNew) != true)
		{
			SLOG_Error("Load ResolvConfFile Error! Name = %s, File = %s",
				spZoneInfo->m_sName.c_str(), spZoneInfo->m_rcfResolvConf.m_sResolvConfFile.c_str());
			memset(&spZoneInfo->m_ssDNSAddr, 0, sizeof(spZoneInfo->m_ssDNSAddr));
			spZoneInfo->m_bIsDNSAddrOK = false;
			continue;
		}

		if (!spZoneInfo->m_bIsDNSAddrOK ||
			memcmp(&spZoneInfo->m_ssDNSAddr, &ziNew.m_ssDNSAddr, sizeof(spZoneInfo->m_ssDNSAddr)) != 0)
		{
			spZoneInfo->m_ssDNSAddr = ziNew.m_ssDNSAddr;
			spZoneInfo->m_bIsDNSAddrOK = true;
			SLOG_Info("Reload resolv file %s -> %s",
				spZoneInfo->m_rcfResolvConf.m_sResolvConfFile.c_str(),
				Util::AddrToString(spZoneInfo->m_ssDNSAddr).c_str());
		}
	}
}

bool Config::ReloadResolvConf(ZoneInfo &ziZoneInfo)
{
	bool ret = false;
	char cLineBuf[1024];
	FILE* f = NULL;
	char* line = NULL;
	int gotone = 0;

	if ((f = fopen(ziZoneInfo.m_rcfResolvConf.m_sResolvConfFile.c_str(), "r")) == NULL)
	{
		SLOG_Error("FOpen ResolvConfFile Error! File = %s", ziZoneInfo.m_rcfResolvConf.m_sResolvConfFile.c_str());
		goto end;
	}

	while ((line = fgets(cLineBuf, sizeof(cLineBuf), f)))
	{
		char* token = strtok(line, " \t\n\r");

		if (!token)
			continue;

		if (strcmp(token, "nameserver") != 0)
			continue;

		if (!(token = strtok(NULL, " \t\n\r")))
			continue;

		// v4 v6 都接受，仍然只取第一条能解析的
		if (ziZoneInfo.SetDNSAddrFromString(token) != true)
			continue;

		gotone = 1;
		break; // 只取第一个
	}

	if (gotone != 1)
		goto end;

	ziZoneInfo.SetDNSPort(ziZoneInfo.m_nDNSPort);

	ret = true;
end:
	if (f != NULL)
		fclose(f);
	return ret;
}
