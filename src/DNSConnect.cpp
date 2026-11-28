#include "stdafx.h"

DNSConnect::DNSConnect()
{
	m_ifInterface = NULL;
	m_fdEPoll = -1;
	m_fdSock = -1;
	m_nIndex = 0;
	m_bIsTCP = false;
	m_bConnecting = false;
	m_bDisconnected = true;
	m_szWriteOffset = 0;
}

void DNSConnect::SetInterface(InterfaceDNSConnect *ifInterface)
{
	m_ifInterface = ifInterface;
}

bool DNSConnect::Init(int fdSock, int fdEPoll, bool bIsTCP, bool bConnecting)
{
	m_fdSock = fdSock;
	m_fdEPoll = fdEPoll;
	m_bIsTCP = bIsTCP;
	m_bConnecting = bConnecting;
	m_bDisconnected = (fdSock == -1);
	m_szWriteOffset = 0;
	m_sReadBuffer.clear();
	m_lsWriteQueue.clear();

	if (m_fdSock == -1)
		return false;

	addfd(m_fdEPoll, m_fdSock, m_bConnecting ? (EPOLLIN | EPOLLOUT) : EPOLLIN, false);
	return true;
}

void DNSConnect::Exit()
{
	if (m_fdSock != -1)
	{
		if (!m_bDisconnected)
			removefd(m_fdEPoll, m_fdSock);
		close(m_fdSock);
		m_fdSock = -1;
	}
	m_bDisconnected = true;
	m_bConnecting = false;
	m_sReadBuffer.clear();
	m_lsWriteQueue.clear();
	m_szWriteOffset = 0;
}

void DNSConnect::Read()
{
	if (m_bDisconnected)
		return;
	if (m_bIsTCP)
		ReadTCP();
	else
		ReadUDP();
}

void DNSConnect::ReadUDP()
{
	std::string sDNSData;
	std::string sName;
	std::list<unsigned int> luIPs;
	std::list<IPv6Addr> luIP6s;
	unsigned short uFlag = 0;
	unsigned short uID = 0;
	unsigned short uQType = 0;
	bool bIsParseOK = false;
	int iLen = 0;

	sDNSData.resize(DEF_PKG_LEN);
	if ((iLen = recv(m_fdSock, &sDNSData[0], sDNSData.size(), 0)) <= 0)
	{
		if (iLen < 0 && errno != EINTR && errno != EWOULDBLOCK && errno != EAGAIN)
			Disconnect();
		return;
	}
	sDNSData.resize(iLen);

	bIsParseOK = Rfc1035::ParseResponseA(sDNSData, &uID, &uFlag, sName, &uQType, luIPs, luIP6s);

	if (m_ifInterface)
		m_ifInterface->DNSQueryResult(m_nIndex, uID, uQType, uFlag, bIsParseOK, luIPs, luIP6s, sDNSData);
}

void DNSConnect::ReadTCP()
{
	char cBuf[DEF_PKG_LEN];

	if (m_bConnecting)
		return;

	while (!m_bDisconnected)
	{
		ssize_t nLen = recv(m_fdSock, cBuf, sizeof(cBuf), 0);
		if (nLen == 0)
		{
			Disconnect();
			return;
		}
		if (nLen < 0)
		{
			if (errno == EINTR)
				continue;
			if (errno == EWOULDBLOCK || errno == EAGAIN)
				break;
			Disconnect();
			return;
		}

		m_sReadBuffer.append(cBuf, (size_t)nLen);

		while (m_sReadBuffer.size() >= 2)
		{
			unsigned short uPkgLen = (unsigned short)(((unsigned char)m_sReadBuffer[0] << 8) |
				(unsigned char)m_sReadBuffer[1]);
			if (uPkgLen == 0 || uPkgLen > DEF_PKG_LEN)
			{
				Disconnect();
				return;
			}
			if (m_sReadBuffer.size() < (size_t)2 + uPkgLen)
				break;

			std::string sDNSData(m_sReadBuffer.data() + 2, uPkgLen);
			m_sReadBuffer.erase(0, (size_t)2 + uPkgLen);

			std::string sName;
			std::list<unsigned int> luIPs;
			std::list<IPv6Addr> luIP6s;
			unsigned short uFlag = 0;
			unsigned short uID = 0;
			unsigned short uQType = 0;
			bool bIsParseOK = Rfc1035::ParseResponseA(sDNSData, &uID, &uFlag, sName, &uQType, luIPs, luIP6s);

			if (m_ifInterface)
				m_ifInterface->DNSQueryResult(m_nIndex, uID, uQType, uFlag, bIsParseOK, luIPs, luIP6s, sDNSData);
			if (m_bDisconnected)
				return;
		}

		if (m_sReadBuffer.size() > (size_t)2 + DEF_PKG_LEN)
		{
			Disconnect();
			return;
		}
	}
}

void DNSConnect::Write()
{
	if (m_bDisconnected)
		return;

	if (m_bConnecting)
	{
		int err = 0;
		socklen_t len = sizeof(err);
		if (getsockopt(m_fdSock, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0)
		{
			SLOG_Debug("fd %d tcp connect failed, errno = %d", m_fdSock, err);
			Disconnect();
			return;
		}
		m_bConnecting = false;
	}

	while (m_lsWriteQueue.size() > 0)
	{
		const std::string &sFront = m_lsWriteQueue.front();
		if (m_bIsTCP)
		{
			ssize_t n = send(m_fdSock, sFront.c_str() + m_szWriteOffset, sFront.size() - m_szWriteOffset, MSG_NOSIGNAL);
			if (n < 0)
			{
				if (errno == EINTR)
					continue;
				if (errno == EWOULDBLOCK || errno == EAGAIN)
					break;
				Disconnect();
				return;
			}
			m_szWriteOffset += (size_t)n;
			if (m_szWriteOffset >= sFront.size())
			{
				m_lsWriteQueue.pop_front();
				m_szWriteOffset = 0;
			}
		}
		else
		{
			if (send(m_fdSock, sFront.c_str(), sFront.size(), MSG_NOSIGNAL) < 0 &&
				(errno == EINTR || errno == EWOULDBLOCK || errno == EAGAIN))
				break;
			// 发出去了，或者是发不出去的错误：都不再留着
			m_lsWriteQueue.pop_front();
		}
	}

	UpdateEvents();
}

// 上游报错或对端关闭：移出 epoll 并清掉缓冲，防止水平触发空转或重复通知
void DNSConnect::Disconnect()
{
	if (m_bDisconnected)
		return;
	m_bDisconnected = true;
	m_bConnecting = false;
	if (m_fdSock != -1)
		removefd(m_fdEPoll, m_fdSock);
	m_sReadBuffer.clear();
	m_lsWriteQueue.clear();
	m_szWriteOffset = 0;
	if (m_ifInterface)
		m_ifInterface->DNSQueryDisconnect(m_nIndex);
}

bool DNSConnect::SendDNSQueryBuffer(std::string &sBuffer)
{
	if (m_fdSock == -1 || m_bDisconnected)
		return false;

	if (m_bIsTCP)
	{
		if (sBuffer.size() == 0 || sBuffer.size() > 0xFFFF || m_lsWriteQueue.size() >= DEF_MAX_WRITE_QUEUE)
			return false;

		std::string sFramed;
		sFramed.reserve(2 + sBuffer.size());
		sFramed.push_back((char)((sBuffer.size() >> 8) & 0xFF));
		sFramed.push_back((char)(sBuffer.size() & 0xFF));
		sFramed.append(sBuffer);
		m_lsWriteQueue.push_back(sFramed);

		if (!m_bConnecting && m_lsWriteQueue.size() == 1)
			Write();
		else
			UpdateEvents();
		return !m_bDisconnected;
	}

	if (m_lsWriteQueue.size() == 0)
	{
		if (send(m_fdSock, sBuffer.c_str(), sBuffer.size(), MSG_NOSIGNAL) >= 0)
			return true;
		if (errno != EINTR && errno != EWOULDBLOCK && errno != EAGAIN)
			return false;
	}

	if (m_lsWriteQueue.size() >= DEF_MAX_WRITE_QUEUE)
		return false;

	m_lsWriteQueue.push_back(sBuffer);
	UpdateEvents();
	return true;
}

void DNSConnect::UpdateEvents()
{
	if (m_bDisconnected || m_fdSock == -1)
		return;

	epoll_event event;
	event.data.fd = m_fdSock;
	event.events = EPOLLIN | EPOLLRDHUP;
	if (m_bConnecting || m_lsWriteQueue.size() > 0)
		event.events |= EPOLLOUT;
	epoll_ctl(m_fdEPoll, EPOLL_CTL_MOD, m_fdSock, &event);
}
