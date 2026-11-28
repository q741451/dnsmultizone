#ifndef _CONFIG_TYPE_H
#define _CONFIG_TYPE_H

// IPv6 地址按网络字节序原样存放，字典序即数值序，排序/比较/二分全部用 memcmp
class IPv6Addr
{
public:
	IPv6Addr() { memset(m_cAddr, 0, sizeof(m_cAddr)); }
	unsigned char m_cAddr[16];
};

class IPItemInfo
{
public:
	IPItemInfo() {
		m_nIP = 0;
		m_nMask = UINT32_MAX;
	}
	bool SetFromString(const char *cIP);
	int MatchCompare(unsigned int nIP)
	{
		unsigned int nMaskIP = nIP & m_nMask;
		if (nMaskIP == m_nIP)
			return 0;

		if (nMaskIP > m_nIP)
			return 1;

		return -1;
	}
	unsigned int m_nIP;
	unsigned int m_nMask;
};

class IPItemInfo6
{
public:
	IPItemInfo6() { m_nPrefix = 128; }
	bool SetFromString(const char *cIP);
	int MatchCompare(const unsigned char *cIP)
	{
		unsigned char cMaskIP[16];

		ApplyMask(cIP, m_nPrefix, cMaskIP);
		return memcmp(cMaskIP, m_iaAddr.m_cAddr, sizeof(cMaskIP));
	}
	static void ApplyMask(const unsigned char *cIP, unsigned int nPrefix, unsigned char *cOut)
	{
		unsigned int i = 0;

		for (i = 0; i < 16; i++)
		{
			unsigned int nBitLeft = (nPrefix > i * 8) ? (nPrefix - i * 8) : 0;

			if (nBitLeft >= 8)
				cOut[i] = cIP[i];
			else if (nBitLeft == 0)
				cOut[i] = 0;
			else
				cOut[i] = (unsigned char)(cIP[i] & (0xFF << (8 - nBitLeft)));
		}
	}
	IPv6Addr m_iaAddr;
	unsigned int m_nPrefix;
};

// 一份 ipList 只放一族地址，族由配置声明（family 4 / 6）
class IPInfo
{
public:
	IPInfo() {
		m_nFamily = 0;
		m_bIsDeny = false;
		m_bIsInverseIPList = false;
	}
	bool LoadFile();
	bool CheckIsMatch(unsigned int nIP);
	bool CheckIsMatch(const unsigned char *cIP);
	int m_nFamily;
	bool m_bIsDeny;
	bool m_bIsInverseIPList;
	std::string m_sFileName;
	std::vector<std::shared_ptr<IPItemInfo>> m_siIPItems;
	std::vector<std::shared_ptr<IPItemInfo6>> m_siIPItems6;
};

class ResolvConf
{
public:
	std::string m_sResolvConfFile;
};

class ZoneInfo
{
public:
	ZoneInfo() {
		m_nPriority = 0;
		memset(&m_ssDNSAddr, 0, sizeof(m_ssDNSAddr));
		m_bIsDNSAddrOK = false;
		m_nDNSPort = 0;
		m_bIsDenyNXDomain = false;
		m_bIsDropIPv4 = false;
		m_bIsDropIPv6 = false;
		m_bIsUpstreamDown = false;
		m_bHasV4 = false;
		m_bHasV6 = false;
		m_bIsTCP = false;
		m_uSoMark = 0;
	}
	std::string m_sName;
	unsigned int m_nPriority;
	ResolvConf m_rcfResolvConf;
	bool m_bIsDNSAddrOK;
	// 这个上游是否用 NXDOMAIN 屏蔽域名。默认 false，即把 NXDOMAIN 当作
	// 正常的"名字不存在"，按优先级取用；置 true 才视为否定并让位
	bool m_bIsDenyNXDomain;
	// 本 zone 胜出时，应答里去掉这一族的地址
	bool m_bIsDropIPv4;
	bool m_bIsDropIPv6;
	bool m_bIsUpstreamDown;		// 已报过不可用，恢复前不再重复报
	// 有没有这一族的 ipList：没有就不参与这一族的 A / AAAA，也不判 HTTPS 里这一族的 hint
	bool m_bHasV4;
	bool m_bHasV6;
	struct sockaddr_storage m_ssDNSAddr;	// 上游地址，v4/v6 都放这里
	unsigned short m_nDNSPort;
	bool m_bIsTCP;			// false: UDP（默认），true: TCP（RFC 1035 2B 长度头）
	unsigned int m_uSoMark;		// 上游 socket SO_MARK，0 表示不打标
	bool SetDNSAddrFromString(const char *cAddr);
	void SetDNSPort(unsigned short nPort);
	socklen_t GetDNSAddrLen() const;
	bool CheckIsMatch(unsigned int nIP);
	bool CheckIsMatch(const unsigned char *cIP);
	std::vector<std::shared_ptr<IPInfo>> m_siIPInfos;
};

#endif


