#include "stdafx.h"

DNSQureyWork::DNSQureyWork()
{
	m_ifInterface = NULL;
	m_fdEPoll = -1;
	m_spServerConnect = std::make_shared<ServerConnect>();
	m_spServerConnect->SetInterface(this);
	Clear();
}

// A / AAAA 只问有这一族 ipList 的 zone；其余类型所有 zone 都参与
static bool ZoneTakesPart(const ZoneInfo &ziZoneInfo, unsigned short uQType)
{
	if (uQType == Rfc1035::DEF_TYPE_A)
		return ziZoneInfo.m_bHasV4;
	if (uQType == Rfc1035::DEF_TYPE_AAAA)
		return ziZoneInfo.m_bHasV6;
	return true;
}

void DNSQureyWork::SetInterface(InterfaceDNSQureyWork *ifInterface)
{
	m_ifInterface = ifInterface;
}

bool DNSQureyWork::Init(const sockaddr_storage &addrClient, int fdEPoll)
{
	unsigned int i = 0;

	m_fdEPoll = fdEPoll;
	m_sKey = Util::AddrToString(addrClient);
	m_spServerConnect->Init(addrClient);

	SLOG_Debug("ADD client %s", m_sKey.c_str());

	// 只建各 zone 壳子（fd = -1），真正参与查询时再由 EnsureConnect 建连；
	// 销毁仍全部集中在 Exit()
	for (i = 0; i < gConfig.m_vsZoneInfos.size(); i++)
	{
		std::shared_ptr<DNSConnect> spDNSConnect = std::make_shared<DNSConnect>();
		spDNSConnect->Init(-1, m_fdEPoll, gConfig.m_vsZoneInfos[i]->m_bIsTCP, false);
		spDNSConnect->m_nIndex = i;
		spDNSConnect->SetInterface(this);
		m_vsDNSConnects.push_back(spDNSConnect);
	}

	return true;
}

bool DNSQureyWork::EnsureConnect(unsigned int nIndex)
{
	std::shared_ptr<DNSConnect> &spDNSConnect = m_vsDNSConnects[nIndex];
	std::shared_ptr<ZoneInfo> &spZoneInfo = gConfig.m_vsZoneInfos[nIndex];
	bool bConnecting = false;
	int fd = -1;

	if (spDNSConnect->GetSockFd() != -1)
		return !spDNSConnect->IsDisconnected();

	if (spZoneInfo->m_bIsDNSAddrOK == false || (fd = ConnectToHost(*spZoneInfo, &bConnecting)) == -1)
	{
		if (spZoneInfo->m_bIsUpstreamDown == false)
		{
			spZoneInfo->m_bIsUpstreamDown = true;
			SLOG_Warn("zone %s: upstream %s unavailable", spZoneInfo->m_sName.c_str(),
				spZoneInfo->m_bIsDNSAddrOK ? Util::AddrToString(spZoneInfo->m_ssDNSAddr).c_str() : "-");
		}
		return false;
	}

	spDNSConnect->Init(fd, m_fdEPoll, spZoneInfo->m_bIsTCP, bConnecting);
	if (gServer.m_spConnectionManager->SaveItem(fd, spDNSConnect) != true)
	{
		spDNSConnect->Exit();
		return false;
	}

	if (spZoneInfo->m_bIsUpstreamDown)
	{
		spZoneInfo->m_bIsUpstreamDown = false;
		SLOG_Info("zone %s: upstream %s available", spZoneInfo->m_sName.c_str(),
			Util::AddrToString(spZoneInfo->m_ssDNSAddr).c_str());
	}
	SLOG_Debug("ADD child fd %d zone %s upstream %s", fd, spZoneInfo->m_sName.c_str(),
		Util::AddrToString(spZoneInfo->m_ssDNSAddr).c_str());
	return true;
}

void DNSQureyWork::Exit()
{
	std::vector<std::shared_ptr<DNSConnect>>::iterator iterDNSConnect;

	for (iterDNSConnect = m_vsDNSConnects.begin(); iterDNSConnect != m_vsDNSConnects.end(); ++iterDNSConnect)
	{
		if ((*iterDNSConnect)->GetSockFd() != -1)
		{
			SLOG_Debug("DEL child fd %d zone %s", (*iterDNSConnect)->GetSockFd(),
				gConfig.m_vsZoneInfos[(*iterDNSConnect)->m_nIndex]->m_sName.c_str());
			gServer.m_spConnectionManager->DeleteItem((*iterDNSConnect)->GetSockFd());
		}
		else
			SLOG_Debug("DEL child zone %s (no upstream)",
				gConfig.m_vsZoneInfos[(*iterDNSConnect)->m_nIndex]->m_sName.c_str());
			
		(*iterDNSConnect)->Exit();
	}

	SLOG_Debug("DEL client %s", m_sKey.c_str());
}

void DNSQureyWork::Clear()
{
	m_llLastTouch = 0;
	m_vsDNSConnects.clear();
	m_mwDNSQureyWorkItems.clear();
}

void DNSQureyWork::ServerNewWork(unsigned short nID, unsigned short uQType, std::string &sDNSData)
{
	std::map<unsigned short, std::shared_ptr<DNSQureyWorkItem>>::iterator iterDNSQureyWorkItem;
	std::vector<std::shared_ptr<DNSConnect>>::iterator iterDNSConnect;
	std::shared_ptr<DNSQureyWorkItem>	spDNSQureyWorkItem;
	std::shared_ptr<DNSQueryResultItem>		spDNSQueryResultItem;
	std::vector<std::shared_ptr<DNSQueryResultItem>>::iterator iterDNSQueryResultItem;
	int i = 0;

	m_llLastTouch = Util::GetRuntimeInMs();

	// 无ID的不处理
	if (sDNSData.size() < 2)
		return;

	iterDNSQureyWorkItem = m_mwDNSQureyWorkItems.find(nID);
	if (iterDNSQureyWorkItem != m_mwDNSQureyWorkItems.end())
	{
		// 未End的Session再发一遍
		spDNSQureyWorkItem = iterDNSQureyWorkItem->second;
		for (iterDNSQueryResultItem = spDNSQureyWorkItem->m_vsDNSQueryResultItems.begin(), i = 0;
			iterDNSQueryResultItem != spDNSQureyWorkItem->m_vsDNSQueryResultItems.end();
			++iterDNSQueryResultItem, i++)
		{
			if ((*iterDNSQueryResultItem)->m_eState == DNSQueryResultItem::ENUM_STATE_WAIT &&
				!m_vsDNSConnects[i]->IsTCP())
			{
				if (m_vsDNSConnects[i]->SendDNSQueryBuffer(sDNSData) != true)
					(*iterDNSQueryResultItem)->m_eState = DNSQueryResultItem::ENUM_STATE_ERROR;
			}
				
		}

		return;
	}
	else
	{
		// 创建一套，发给参与的 zone；不参与的直接不匹配。第一个 zone 总要问，
		// 都不匹配时给它的应答
		spDNSQureyWorkItem = std::make_shared<DNSQureyWorkItem>();
		spDNSQureyWorkItem->m_nID = nID;
		spDNSQureyWorkItem->m_uQType = uQType;
		for (iterDNSConnect = m_vsDNSConnects.begin(), i = 0; iterDNSConnect != m_vsDNSConnects.end(); ++iterDNSConnect, i++)
		{
			spDNSQueryResultItem = std::make_shared<DNSQueryResultItem>();
			spDNSQureyWorkItem->m_vsDNSQueryResultItems.push_back(spDNSQueryResultItem);
			if (i != 0 && !ZoneTakesPart(*gConfig.m_vsZoneInfos[i], uQType))
				spDNSQueryResultItem->m_eState = DNSQueryResultItem::ENUM_STATE_NOT_MATCH;
			else if (!EnsureConnect(i) || (*iterDNSConnect)->SendDNSQueryBuffer(sDNSData) != true)
				spDNSQueryResultItem->m_eState = DNSQueryResultItem::ENUM_STATE_ERROR;
		}
		m_mwDNSQureyWorkItems[nID] = spDNSQureyWorkItem;

		return;
	}
}

void DNSQureyWork::DNSQueryDisconnect(unsigned int nIndex)
{
	// 该ID的所有正在等待的任务都挂了
	std::map<unsigned short, std::shared_ptr<DNSQureyWorkItem>>::iterator iterDNSQureyWorkItem;

	for (iterDNSQureyWorkItem = m_mwDNSQureyWorkItems.begin(); iterDNSQureyWorkItem != m_mwDNSQureyWorkItems.end(); ++iterDNSQureyWorkItem)
	{
		if (iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState == DNSQueryResultItem::ENUM_STATE_WAIT)
			iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_ERROR;
	}
}

void DNSQureyWork::DNSQueryResult(unsigned int nIndex, unsigned short nID, unsigned short uQType, unsigned short uFlag, bool bIsParseOK,
	std::list<unsigned int> &luIPs, std::list<IPv6Addr> &luIP6s, std::string &sDNSData)
{
	std::map<unsigned short, std::shared_ptr<DNSQureyWorkItem>>::iterator iterDNSQureyWorkItem;
	std::list<unsigned int>::iterator iterIP;
	std::list<IPv6Addr>::iterator iterIP6;
	unsigned int i = 0;
	unsigned int nMatchCount = 0;
	unsigned int nJudgedCount = 0;
	unsigned int nGroupEnd = 0;
	unsigned short uReqType = 0;
	bool bIsSVCB = false;
	bool bUseV4 = false;
	bool bUseV6 = false;

	iterDNSQureyWorkItem = m_mwDNSQureyWorkItems.find(nID);
	if (iterDNSQureyWorkItem == m_mwDNSQureyWorkItems.end())
		return;

	uReqType = iterDNSQureyWorkItem->second->m_uQType;

	// A / AAAA 各看各的族；SVCB/HTTPS 的 hint 只看本 zone 有 ipList 的那一族
	bIsSVCB = (uReqType == Rfc1035::DEF_TYPE_SVCB || uReqType == Rfc1035::DEF_TYPE_HTTPS);
	bUseV4 = (uReqType == Rfc1035::DEF_TYPE_A || (bIsSVCB && gConfig.m_vsZoneInfos[nIndex]->m_bHasV4));
	bUseV6 = (uReqType == Rfc1035::DEF_TYPE_AAAA || (bIsSVCB && gConfig.m_vsZoneInfos[nIndex]->m_bHasV6));

	if (sDNSData.size() == 0)
		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_ERROR;
	else if (ZoneTakesPart(*gConfig.m_vsZoneInfos[nIndex], uReqType) == false)
	{
		// 只为兜底问的第一个 zone
		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_NOT_MATCH;
	}
	else if (Rfc1035::IsIPBearingType(uReqType) == false)
	{
		// 该类型不携带任何 IP，判不出归属，也就没法说它不属于本域，
		// 按优先级取用即可
		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_MATCH;
	}
	else if (bIsParseOK == false || Rfc1035::IsIPBearingType(uQType) == false)
	{
		// 没看懂的应答判不出归属，和出错一样，不能让位
		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_ERROR;
	}
	else
	{
		if (bUseV4)
		{
			for (iterIP = luIPs.begin(); iterIP != luIPs.end(); ++iterIP)
			{
				nJudgedCount++;
				if (gConfig.CheckIsMatch(nIndex, (*iterIP)))
					nMatchCount++;
			}
		}

		if (bUseV6)
		{
			for (iterIP6 = luIP6s.begin(); iterIP6 != luIP6s.end(); ++iterIP6)
			{
				nJudgedCount++;
				if (gConfig.CheckIsMatch(nIndex, (*iterIP6).m_cAddr))
					nMatchCount++;
			}
		}

		if (nJudgedCount == 0)
		{
			// 没有可判定的地址，要区分两种情况：
			// NXDOMAIN 在绝大多数环境里是合法的"这个名字不存在"，搜索域展开和
			// 拼错的域名每天都在产生，一律让位只会让它们白等所有 zone 回齐。
			// 只有确实用 NXDOMAIN 做列表屏蔽的上游才需要 denyNXDomain，此时它
			// 断言的"不存在"不可信，必须让位，否则被屏蔽的域名彻底解析不了。
			// 其余情况都判不出归属：真 NODATA 是这个名字确实没有该类型记录，
			// SERVFAIL 之类是上游自身故障，故障证明不了归属，都按优先级取用。
			if (gConfig.IsDenyNXDomain(nIndex) &&
				Rfc1035::GetRCode(uFlag) == Rfc1035::DEF_RCODE_NXDOMAIN)
				iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_NOT_MATCH;
			else
				iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_MATCH;
		}
		else if (nMatchCount * 2 >= nJudgedCount)
			iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_MATCH;
		else
			iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_eState = DNSQueryResultItem::ENUM_STATE_NOT_MATCH;

		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_luIPs = luIPs;
		iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_luIP6s = luIP6s;
	}

	iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[nIndex]->m_sDNSData = sDNSData;
	
	// 按级放行：前面的级都确定不是自己的，本级才能放行。同级组内谁先命中给谁；
	// 组刚轮到时已有几个命中在等，按书写顺序取第一个。出错不是否定，和没回来的一样挡着
	for (i = iterDNSQureyWorkItem->second->m_nMaxDoneIndex; i < iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems.size(); i = nGroupEnd)
	{
		unsigned int j = 0;
		bool bIsWait = false;

		for (nGroupEnd = i + 1; nGroupEnd < iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems.size() &&
			gConfig.m_vsZoneInfos[nGroupEnd]->m_nPriority == gConfig.m_vsZoneInfos[i]->m_nPriority; nGroupEnd++)
			;

		for (j = i; j < nGroupEnd; j++)
		{
			if (iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[j]->m_eState == DNSQueryResultItem::ENUM_STATE_MATCH)
			{
				// 可以了，通知客户
				SendResult(j, uReqType, iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[j]->m_sDNSData);
				Finish(nID);
				return;
			}
			if (iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[j]->m_eState == DNSQueryResultItem::ENUM_STATE_WAIT ||
				iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[j]->m_eState == DNSQueryResultItem::ENUM_STATE_ERROR)
				bIsWait = true;
		}

		if (bIsWait)
		{
			// 本级还未判定完，先不管
			iterDNSQureyWorkItem->second->m_nMaxDoneIndex = i;
			break;
		}
	}

	if (i == iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems.size())
	{
		// 都确定不是自己的，给第一个 zone 的
		SendResult(0, uReqType, iterDNSQureyWorkItem->second->m_vsDNSQueryResultItems[0]->m_sDNSData);
		Finish(nID);
	}
}

// 胜出的应答发给客户端，按该 zone 的 dropIPv4 / dropIPv6 改过再发；改不了就不发
void DNSQureyWork::SendResult(unsigned int nIndex, unsigned short uQType, std::string &sDNSData)
{
	bool bDropIPv4 = gConfig.IsDropIPv4(nIndex);
	bool bDropIPv6 = gConfig.IsDropIPv6(nIndex);
	std::string sOut;

	if (!bDropIPv4 && !bDropIPv6)
	{
		m_spServerConnect->SendDNSResultBuffer(sDNSData);
		return;
	}

	sOut = sDNSData;
	if (Rfc1035::DropAddress(sOut, uQType, bDropIPv4, bDropIPv6))
		m_spServerConnect->SendDNSResultBuffer(sOut);
}

// 这条查询答完了（或没有可给的应答）；事务里没有待答的查询就请管理器关掉它
void DNSQureyWork::Finish(unsigned short nID)
{
	m_mwDNSQureyWorkItems.erase(nID);
	if (m_mwDNSQureyWorkItems.empty() && m_ifInterface)
		m_ifInterface->DNSQureyWorkClose(m_sKey);
}

int DNSQureyWork::ConnectToHost(ZoneInfo &ziZoneInfo, bool *pbConnecting)
{
	bool ret = false;
	int fd = -1;

	*pbConnecting = false;

	// 上游是什么族就建什么族的 socket
	fd = socket(ziZoneInfo.m_ssDNSAddr.ss_family, ziZoneInfo.m_bIsTCP ? SOCK_STREAM : SOCK_DGRAM, 0);

	if (fd == -1)
		goto end;

	if (ziZoneInfo.m_uSoMark != 0)
	{
		unsigned int uMark = ziZoneInfo.m_uSoMark;
		if (setsockopt(fd, SOL_SOCKET, SO_MARK, &uMark, sizeof(uMark)) != 0)
		{
			SLOG_Error("zone %s: setsockopt SO_MARK 0x%x failed, errno = %d",
				ziZoneInfo.m_sName.c_str(), uMark, errno);
			goto end;
		}
	}

	if (ziZoneInfo.m_bIsTCP)
	{
		int iNoDelay = 1;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &iNoDelay, sizeof(iNoDelay));
		setnonblocking(fd);
	}

	if (connect(fd, (struct sockaddr*)&ziZoneInfo.m_ssDNSAddr, ziZoneInfo.GetDNSAddrLen()) != 0)
	{
		if (ziZoneInfo.m_bIsTCP && errno == EINPROGRESS)
			*pbConnecting = true;
		else
			goto end;
	}

	ret = true;
end:
	if (ret == false)
	{
		if (fd != -1)
		{
			close(fd);
			fd = -1;
		}
	}
	return fd;
}

