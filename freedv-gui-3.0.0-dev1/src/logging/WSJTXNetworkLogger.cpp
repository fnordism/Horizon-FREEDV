//==========================================================================
// Name:            WSJTXNetworkLogger.cpp
//
// Purpose:         Implements logging using the WSJT-X network protocol
// Created:         December 12, 2025
// Authors:         Mooneer Salem
//
// License:
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 3,
//  as published by the Free Software Foundation.  This program is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public
//  License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, see <http://www.gnu.org/licenses/>.
//
//==========================================================================

#include "WSJTXNetworkLogger.h"
#include "git_version.h"

#include "../util/logging/ulog.h"
#include <inttypes.h>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <locale>
#include <algorithm>
#include <stdexcept>

// For htonl etc.
#if defined(WIN32) || defined(__MINGW32__)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif // !_WIN32_WINNT

#include <winsock2.h>
#include <ws2tcpip.h>
#include <ws2def.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#endif // defined(WIN32) || defined(__MINGW32__)

namespace
{
std::string commentsWithModem(const std::string& comments, const std::string& modem)
{
    if (modem.empty() || modem == "SSB") return comments;
    const auto label = "[Mode: " + modem + "]";
    return comments.empty() ? label : label + " " + comments;
}

std::string normalizeLogHost(std::string hostname)
{
    auto lower = hostname;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c);
    });
    return lower == "localhost" ? "127.0.0.1" : hostname;
}

// UdpHandler delivers background packets on a best-effort basis. Logging needs
// the socket result before closing the confirmation dialog.
class CheckedQsoSocket
{
public:
    CheckedQsoSocket(const std::string& host, int port)
    {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
        addrinfo* address = nullptr;
        if (port < 1 || port > 65535 ||
            getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &address) != 0 ||
            !address)
            throw std::runtime_error("Enter a numeric IPv4 or IPv6 address, or localhost, and a valid UDP port.");

        fd_ = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd_ != invalidSocket)
        {
            std::memcpy(&destination_, address->ai_addr, address->ai_addrlen);
            destinationSize_ = static_cast<int>(address->ai_addrlen);
        }
        freeaddrinfo(address);
        if (fd_ == invalidSocket)
            throw std::runtime_error("The operating system could not open a UDP socket.");
    }

    ~CheckedQsoSocket()
    {
#if defined(WIN32) || defined(__MINGW32__)
        closesocket(fd_);
#else
        close(fd_);
#endif
    }

    CheckedQsoSocket(const CheckedQsoSocket&) = delete;
    CheckedQsoSocket& operator=(const CheckedQsoSocket&) = delete;

    void send(const char* packet, int size) const
    {
        if (sendto(fd_, packet, size, 0, reinterpret_cast<const sockaddr*>(&destination_), destinationSize_) != size)
            throw std::runtime_error("The operating system rejected the UDP datagram.");
    }

private:
#if defined(WIN32) || defined(__MINGW32__)
    static constexpr SOCKET invalidSocket = INVALID_SOCKET;
#else
    static constexpr int invalidSocket = -1;
#endif
    decltype(socket(AF_INET, SOCK_DGRAM, 0)) fd_ = invalidSocket;
    sockaddr_storage destination_{};
    int destinationSize_ = 0;
};
}

const std::string WSJTXNetworkLogger::UNIQUE_ID("FreeDV");
const std::string WSJTXNetworkLogger::LOG_MODE("DIGITALVOICE");
const std::string WSJTXNetworkLogger::LOG_SUBMODE("FREEDV");

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<uint32_t>(const uint32_t& obj)
{
    char* ptr = reallocPacket_(sizeof(uint32_t));
    assert(ptr != nullptr);
    
    auto tmp = htonl(obj);
    memcpy(ptr, &tmp, sizeof(uint32_t));

    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<char>(const char& obj)
{
    char* ptr = reallocPacket_(sizeof(char));
    assert(ptr != nullptr);
    
    *((char*)ptr) = obj;
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<signed char>(const signed char& obj)
{
    char* ptr = reallocPacket_(sizeof(signed char));
    assert(ptr != nullptr);
    
    *((signed char*)ptr) = obj;
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<unsigned char>(const unsigned char& obj)
{
    char* ptr = reallocPacket_(sizeof(unsigned char));
    assert(ptr != nullptr);
    
    *((unsigned char*)ptr) = obj;
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<bool>(const bool& obj)
{
    return serialize_((char)(obj ? 1 : 0));
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<uint16_t>(const uint16_t& obj)
{
    char* ptr = reallocPacket_(sizeof(uint16_t));
    assert(ptr != nullptr);
    
    auto tmp = htons(obj);
    memcpy(ptr, &tmp, sizeof(uint16_t));

    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<uint64_t>(const uint64_t& obj)
{
    char* ptr = reallocPacket_(sizeof(uint64_t));
    assert(ptr != nullptr);
    
    auto tmp = __builtin_bswap64(obj);
    memcpy(ptr, &tmp, sizeof(uint64_t));
    
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<double>(const double& obj)
{
    // Doubles are sent as 64 bit IEEE values in network byte order,
    // same as the integer types.
    static_assert(sizeof(double) == sizeof(uint64_t), "double must be 64 bits");
    uint64_t tmp;
    memcpy(&tmp, &obj, sizeof(double));

    return serialize_(tmp);
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<int32_t>(const int32_t& obj)
{
    char* ptr = reallocPacket_(sizeof(int32_t));
    assert(ptr != nullptr);
    
    auto tmp = htonl((uint32_t)obj);
    memcpy(ptr, &tmp, sizeof(int32_t));

    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<int16_t>(const int16_t& obj)
{
    char* ptr = reallocPacket_(sizeof(int16_t));
    assert(ptr != nullptr);
    
    auto tmp = htons((uint16_t)obj);
    memcpy(ptr, &tmp, sizeof(int16_t));
    
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<int64_t>(const int64_t& obj)
{
    char* ptr = reallocPacket_(sizeof(int64_t));
    assert(ptr != nullptr);
    
    auto tmp = __builtin_bswap64((uint64_t)obj);
    memcpy(ptr, &tmp, sizeof(int64_t));

    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<std::string>(const std::string& obj)
{
    char* ptr = reallocPacket_(obj.size() + sizeof(uint32_t));
    assert(ptr != nullptr);
    
    auto tmp = htonl(obj.size());
    memcpy(ptr, &tmp, sizeof(uint32_t));
    memcpy(ptr + sizeof(uint32_t), obj.c_str(), obj.size());
    
    return *this;
}

template<>
WSJTXNetworkLogger::PacketBuilder& WSJTXNetworkLogger::PacketBuilder::serialize_<WSJTXNetworkLogger::jdate_clock::time_point>(const WSJTXNetworkLogger::jdate_clock::time_point& obj)
{
    int64_t julianDay = 0;
    uint32_t msSinceMidnight = 0;
    splitJulianDate_(obj, julianDay, msSinceMidnight);
        
    *this   << julianDay
            << msSinceMidnight
            << (unsigned char)1     // UTC
                ;
    return *this;
}

void WSJTXNetworkLogger::splitJulianDate_(jdate_clock::time_point const& julianDate, int64_t& julianDay, uint32_t& msSinceMidnight)
{
    // Not using C++20, so we need to manually define this.
    using day_duration = std::chrono::duration<int64_t, std::ratio<86400>>;
    const int64_t MS_PER_DAY = 86400000;

    auto sinceEpoch = julianDate.time_since_epoch();
    auto julianDays = std::chrono::floor<day_duration>(sinceEpoch);
    auto julianFracDay = sinceEpoch - julianDays;

    // Dates are held as a (floating point) number of days, which can't
    // represent most times of day exactly. Round to the nearest millisecond
    // rather than truncating, or a time on the second gets sent as the
    // millisecond before it (and so appears as the previous second).
    julianDay = julianDays.count();
    int64_t ms = std::chrono::round<std::chrono::milliseconds>(julianFracDay).count();
    if (ms >= MS_PER_DAY)
    {
        ms -= MS_PER_DAY;
        julianDay++;
    }
    msSinceMidnight = (uint32_t)ms;
}

WSJTXNetworkLogger::WSJTXNetworkLogger(std::string hostname, int port, int heartbeatIntervalMs)
    : heartbeatTimer_(heartbeatIntervalMs, [&](ThreadedTimer&) {
        sendHeartbeat_();
    }, true)
    , reportHostname_(normalizeLogHost(std::move(hostname)))
    , reportPort_(port)
{
    open("", 0, reportHostname_.c_str(), reportPort_);
    heartbeatTimer_.start();
    sendHeartbeat_();
}

WSJTXNetworkLogger::~WSJTXNetworkLogger()
{
    heartbeatTimer_.stop();
    close();
}

bool WSJTXNetworkLogger::matchesDestination(const std::string& hostname, int port) const
{
    return reportHostname_ == normalizeLogHost(hostname) && reportPort_ == port;
}

void WSJTXNetworkLogger::logContact(std::chrono::time_point<std::chrono::system_clock> logTime, std::string dxCall, std::string dxGrid, std::string myCall, std::string myGrid, uint64_t freqHz, std::string reportRx, std::string reportTx, std::string name, std::string comments, int snr)
{
    logContactWithMode(logTime, dxCall, dxGrid, myCall, myGrid, freqHz, reportRx, reportTx, name, comments, snr, {});
}

const std::string& WSJTXNetworkLogger::adifMode(const std::string& modem)
{
    static const std::string ssb("SSB");
    return modem == "SSB" ? ssb : LOG_MODE;
}

const std::string& WSJTXNetworkLogger::adifSubmode(const std::string& modem)
{
    static const std::string none;
    return modem == "SSB" || modem.starts_with("NORA ") || modem == "Mondrian" ||
        modem == "PACE V1" || modem == "Escher" ? none : LOG_SUBMODE;
}

void WSJTXNetworkLogger::logContactWithMode(std::chrono::system_clock::time_point logTime,
    const std::string& dxCall, const std::string& dxGrid, const std::string& myCall, const std::string& myGrid,
    uint64_t freqHz, const std::string& reportRx, const std::string& reportTx, const std::string& name,
    const std::string& comments, int snr, const std::string& modem)
{
    const auto& mode = adifMode(modem);
    const auto& submode = adifSubmode(modem);
    const CheckedQsoSocket socket(reportHostname_, reportPort_);
    // A receiver may register a client by source endpoint. Announce the
    // checked logging socket before sending its status and contact packets.
    PacketBuilder heartbeat;
    buildHeartbeat_(heartbeat);
    socket.send(heartbeat.getPacket(), heartbeat.getPacketSize());
    auto currentTimeAsJulian = sys_to_jdate(logTime);

    // Send status message so loggers have the correct RX frequency
    PacketBuilder statusBuilder;
    statusBuilder << (uint32_t)1
                  << UNIQUE_ID
                  << freqHz
                  << mode
                  << dxCall
                  << std::string("") // report
                  << mode            // TX mode
                  << true            // TX enabled
                  << false           // transmitting - TBD
                  << true            // decoding - TBD
                  << (uint32_t)0     // RX DF
                  << (uint32_t)0     // TX DF
                  << myCall
                  << myGrid
                  << dxGrid
                  << false           // TX watchdog - TBD
                  << submode
                  << false           // fast mode - TBD
                  << (uint8_t)0      // Special Operation Mode - TBD
                  << (uint32_t)0     // Frequency tolderance - TBD
                  << (uint32_t)0     // T/R period - TBD
                  << std::string("") // config name - TBD
                  << std::string("") // TX message - TBD
                  ;
    socket.send(statusBuilder.getPacket(), statusBuilder.getPacketSize());
    
    int64_t julianDay = 0;
    uint32_t msSinceMidnight = 0;
    splitJulianDate_(currentTimeAsJulian, julianDay, msSinceMidnight);
    
    // Send decode message for SNR
    if (snr > UNKNOWN_SNR)
    {
        PacketBuilder decodeBuilder;
        decodeBuilder << (uint32_t)2
                      << UNIQUE_ID
                      << false
                      << msSinceMidnight // time
                      << (int32_t)snr
                      << (double)0.0 // delta time
                      << (uint32_t)0 // delta freq
                      << mode
                      << std::string("") // message
                      << false // low confidence 
                      << false // off air
                      ;
        socket.send(decodeBuilder.getPacket(), decodeBuilder.getPacketSize());
    }
    
    // Send actual log request
    PacketBuilder builder;
    builder << (uint32_t)5
            << UNIQUE_ID
            << currentTimeAsJulian // time off
            << dxCall
            << dxGrid
            << freqHz
            << mode
            << reportTx            // report TX
            << reportRx            // report RX
            << std::string("")     // TX power
            << commentsWithModem(comments, modem)
            << name                // name
            << currentTimeAsJulian // time on
            << myCall              // operator call
            << myCall
            << myGrid
            << std::string("")     // exchange sent
            << std::string("")     // exchange RX
            << std::string("")     // ADIF propagation mode
                ;
    
    socket.send(builder.getPacket(), builder.getPacketSize());

    // WSJT-X Logged ADIF (type 12) is the contact record Horizon LOG imports.
    // Keep type 5 above for consumers that implement the older log message.
    const auto adif = formatAdif(logTime, dxCall, dxGrid, myCall, myGrid, freqHz,
        reportRx, reportTx, name, comments, modem);
    PacketBuilder loggedAdif;
    loggedAdif << uint32_t(12) << UNIQUE_ID << adif;
    socket.send(loggedAdif.getPacket(), loggedAdif.getPacketSize());
}

std::string WSJTXNetworkLogger::formatAdif(std::chrono::system_clock::time_point logTime,
    const std::string& dxCall, const std::string& dxGrid, const std::string& myCall,
    const std::string& myGrid, uint64_t freqHz, const std::string& reportRx,
    const std::string& reportTx, const std::string& name, const std::string& comments, const std::string& modem)
{
    using namespace std::chrono;
    const auto day = floor<days>(logTime);
    const year_month_day utcDate(day);
    const hh_mm_ss utcTime(floor<seconds>(logTime) - day);
    std::ostringstream date, time, frequency;
    date.imbue(std::locale::classic());
    time.imbue(std::locale::classic());
    frequency.imbue(std::locale::classic());
    date << std::setfill('0') << std::setw(4) << int(utcDate.year())
         << std::setw(2) << unsigned(utcDate.month()) << std::setw(2) << unsigned(utcDate.day());
    time << std::setfill('0') << std::setw(2) << utcTime.hours().count()
         << std::setw(2) << utcTime.minutes().count() << std::setw(2) << utcTime.seconds().count();
    frequency << freqHz / 1000000 << '.' << std::setfill('0') << std::setw(6) << freqHz % 1000000;

    std::string adif = "Horizon FREEDV\n<ADIF_VER:5>3.1.4\n<PROGRAMID:6>FreeDV\n<EOH>\n";
    auto field = [&adif](const char* key, const std::string& value) {
        if (!value.empty())
            adif += std::string("<") + key + ':' + std::to_string(value.size()) + '>' + value;
    };
    field("CALL", dxCall);
    field("GRIDSQUARE", dxGrid);
    field("STATION_CALLSIGN", myCall);
    field("MY_GRIDSQUARE", myGrid);
    field("QSO_DATE", date.str());
    field("TIME_ON", time.str());
    field("QSO_DATE_OFF", date.str());
    field("TIME_OFF", time.str());
    field("FREQ", frequency.str());
    field("MODE", adifMode(modem));
    field("SUBMODE", adifSubmode(modem));
    field("APP_FREEDV_MODEM", modem);
    field("RST_SENT", reportTx);
    field("RST_RCVD", reportRx);
    field("NAME", name);
    field("COMMENT", commentsWithModem(comments, modem));
    return adif + "<EOR>";
}

void WSJTXNetworkLogger::sendStationSelection(const std::string& callsign, const std::string& stationCallsign)
{
    // Horizon Log extension: prefill the radio desk without importing an ADIF record.
    PacketBuilder selection;
    selection << uint32_t(0x48464456) << std::string("Horizon FREEDV") << callsign << stationCallsign;
    send(reportHostname_.c_str(), reportPort_, selection.getPacket(), selection.getPacketSize()).wait();
}

void WSJTXNetworkLogger::sendHeartbeat_()
{
    PacketBuilder builder;
    buildHeartbeat_(builder);
    send(reportHostname_.c_str(), reportPort_, builder.getPacket(), builder.getPacketSize()).wait();
}

void WSJTXNetworkLogger::buildHeartbeat_(PacketBuilder& builder)
{
    builder << (uint32_t)0;
    builder << UNIQUE_ID;
    builder << MAX_SCHEMA_VER;
    builder << GetFreeDVVersion();
    builder << std::string("");
}

WSJTXNetworkLogger::PacketBuilder::PacketBuilder()
    : packet_(nullptr)
    , packetSize_(0)
{
    // Initialize with header
    *this << (uint32_t)0xadbccbda;     // magic number
    *this << MAX_SCHEMA_VER;           // schema version
}

WSJTXNetworkLogger::PacketBuilder::~PacketBuilder()
{
    delete[] packet_;
}

char* WSJTXNetworkLogger::PacketBuilder::getPacket() const
{
    return packet_;
}

int WSJTXNetworkLogger::PacketBuilder::getPacketSize() const
{
    return packetSize_;
}

char* WSJTXNetworkLogger::PacketBuilder::reallocPacket_(int addSize)
{
    char* newPacket = new char[packetSize_ + addSize];
    assert(newPacket != nullptr);
        
    char *returnVal = newPacket + packetSize_;
    if (packet_ != nullptr)
    {
        // Copy existing data to new packet.
        memcpy(newPacket, packet_, packetSize_);
        
        delete[] packet_;
    }
    
    packetSize_ += addSize;
    packet_ = newPacket;
    return returnVal;
}
