#ifndef _DNS_CONNECT_H
#define _DNS_CONNECT_H


class InterfaceDNSConnect
{
public:
	virtual void DNSQueryDisconnect(unsigned int nIndex) = 0;
	virtual void DNSQueryResult(unsigned int nIndex, unsigned short nID, unsigned short uQType, unsigned short uFlag, bool bIsParseOK,
		std::list<unsigned int> &luIPs, std::list<IPv6Addr> &luIP6s, std::string &sDNSData) = 0;
};

// 一个 zone 的上游：connect 到上游地址的 UDP 或 TCP socket
class DNSConnect
{
public:
	DNSConnect();
	~DNSConnect() {}

public:
	void SetInterface(InterfaceDNSConnect *ifInterface);
	bool Init(int fdSock, int fdEPoll, bool bIsTCP = false, bool bConnecting = false);	// fdSock 为 -1：无可用上游
	void Exit();

	int GetSockFd() { return m_fdSock; }
	bool IsTCP() const { return m_bIsTCP; }
	bool IsDisconnected() const { return m_bDisconnected; }

	void Read();
	void Write();
	void Disconnect();

	bool SendDNSQueryBuffer(std::string &sBuffer);

public:
	unsigned int m_nIndex;

private:
	static const unsigned int DEF_PKG_LEN = 0x1000;	// EDNS 应答常到 1232 字节
	static const size_t DEF_MAX_WRITE_QUEUE = 64;

	InterfaceDNSConnect *m_ifInterface;
	int m_fdEPoll;
	int m_fdSock;
	bool m_bIsTCP;
	bool m_bConnecting;
	bool m_bDisconnected;
	std::string m_sReadBuffer;		// TCP 流式收包缓冲
	size_t m_szWriteOffset;			// TCP 队头已发送偏移
	std::list<std::string> m_lsWriteQueue;	// 发送缓冲满或建连中暂存

	void ReadUDP();
	void ReadTCP();
	void UpdateEvents();
};

#endif
