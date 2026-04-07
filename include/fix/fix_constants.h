#pragma once

// FIX Protocol Constants
// All tag numbers and enumeration values for FIX 4.2/4.4

namespace fix {

// ============================================================
// Delimiter: SOH (0x01) separates tag=value pairs in FIX
// ============================================================
static constexpr char SOH = '\x01';

// ============================================================
// FIX Tag Numbers (subset needed for our engine)
// ============================================================
namespace tag {
    static constexpr int BeginString       = 8;
    static constexpr int BodyLength        = 9;
    static constexpr int MsgType           = 35;
    static constexpr int SenderCompID      = 49;
    static constexpr int TargetCompID      = 56;
    static constexpr int MsgSeqNum         = 34;
    static constexpr int SendingTime       = 52;
    static constexpr int CheckSum          = 10;

    // Logon
    static constexpr int EncryptMethod     = 98;
    static constexpr int HeartBtInt        = 108;
    static constexpr int ResetSeqNumFlag   = 141;

    // Order fields
    static constexpr int ClOrdID           = 11;
    static constexpr int OrigClOrdID       = 41;
    static constexpr int OrderID           = 37;
    static constexpr int ExecID            = 17;
    static constexpr int ExecType          = 150;
    static constexpr int OrdStatus         = 39;
    static constexpr int Symbol            = 55;
    static constexpr int Side              = 54;
    static constexpr int OrderQty          = 38;
    static constexpr int OrdType           = 40;
    static constexpr int Price             = 44;
    static constexpr int TimeInForce       = 59;
    static constexpr int TransactTime      = 60;
    static constexpr int LeavesQty         = 151;
    static constexpr int CumQty            = 14;
    static constexpr int AvgPx             = 6;
    static constexpr int Text              = 58;
    static constexpr int Account           = 1;

    // Session
    static constexpr int BeginSeqNo        = 7;
    static constexpr int EndSeqNo          = 16;
    static constexpr int GapFillFlag       = 123;
    static constexpr int NewSeqNo          = 36;
    static constexpr int TestReqID         = 112;
    static constexpr int RefSeqNum         = 45;
    static constexpr int SessionRejectReason = 373;
}

// ============================================================
// MsgType values (tag 35)
// ============================================================
namespace msgtype {
    static constexpr char Heartbeat         = '0';
    static constexpr char TestRequest       = '1';
    static constexpr char ResendRequest     = '2';
    static constexpr char Reject            = '3';
    static constexpr char SequenceReset     = '4';
    static constexpr char Logout            = '5';
    static constexpr char Logon             = 'A';
    static constexpr char NewOrderSingle    = 'D';
    static constexpr char OrderCancelReplace = 'G';
    static constexpr char OrderCancelRequest = 'F';
    static constexpr char ExecutionReport   = '8';
}

// ============================================================
// OrdStatus / ExecType values
// ============================================================
namespace ordstatus {
    static constexpr char New               = '0';
    static constexpr char PartialFill       = '1';
    static constexpr char Filled            = '2';
    static constexpr char Cancelled         = '4';
    static constexpr char Replaced          = '5';
    static constexpr char PendingCancel     = '6';
    static constexpr char Rejected          = '8';
    static constexpr char PendingNew        = 'A';
    static constexpr char PendingReplace    = 'E';
}

// ============================================================
// Side values
// ============================================================
namespace side {
    static constexpr char Buy  = '1';
    static constexpr char Sell = '2';
}

// ============================================================
// OrdType values
// ============================================================
namespace ordtype {
    static constexpr char Market = '1';
    static constexpr char Limit  = '2';
}

// ============================================================
// FIX version strings
// ============================================================
static constexpr const char* FIX42 = "FIX.4.2";
static constexpr const char* FIX44 = "FIX.4.4";

} // namespace fix
