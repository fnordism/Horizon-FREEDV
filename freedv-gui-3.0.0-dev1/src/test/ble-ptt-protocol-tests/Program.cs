using static BlePttProfile;
using static BlePttEvent;
using static BlePttProtocol;
static void Check(bool value, string name)
{
    if (!value) throw new Exception("FAIL: " + name);
    Console.WriteLine("PASS: " + name);
}
Check(Decode(Bp02, "ELET1"u8) == Press,"BP-02 press");
Check(Decode(Bp02, "ELET2"u8) == Release,"BP-02 release");
Check(Decode(Bp02, "BATT("u8) == Ignore,"BP-02 battery report ignored");
Check(Decode(Bp02, "ELET3"u8) == Ignore,"BP-02 unknown event ignored");
Check(Decode(Bp02, "ELET1x"u8) == Ignore,"BP-02 malformed report ignored");
Check(Decode(Bp02, [1]) == Ignore,"BP-02 ignores PRYME press");
Check(Decode(Bp02, [0]) == Ignore,"BP-02 ignores PRYME release");
Check(Decode(Pryme, [1]) == Press,"PRYME press");
Check(Decode(Pryme, [0]) == Release,"PRYME release");
Check(Decode(Pryme, [2]) == Ignore,"PRYME unknown event ignored");
Check(Decode(Pryme, "ELET1"u8) == Ignore,"PRYME ignores BP-02 data");
Check(Decode(Pryme, [1,0]) == Ignore,"PRYME malformed report ignored");
Check(IsCandidate("ELET-PTT60B02A", []),"BP-02 advertised device name");
Check(IsCandidate("AnyTone BP-02", []),"BP-02 alternate name");
Check(IsCandidate("BP02", []),"BP02 plain name");
Check(IsCandidate("", [Service(Bp02)]),"Unnamed BP-02 service");
Check(IsCandidate("PRYME PTT-Z", []),"PRYME device name");
Check(IsCandidate("", [Service(Pryme)]),"Unnamed PRYME service");
Check(!IsCandidate("Bluetooth headphones", []),"Unrelated device excluded");
Check(ProfileOrder("ELET-PTT60B02A").SequenceEqual(new[]{Bp02,Pryme}),"BP-02 profile preferred");
Check(ProfileOrder("PRYME PTT-Z").SequenceEqual(new[]{Pryme,Bp02}),"PRYME profile preferred");
Check(Service(Bp02)==Guid.Parse("0000ff01-0000-1000-8000-00805f9b34fb"),"BP-02 service UUID");
Check(Characteristic(Bp02)==Guid.Parse("0000ff02-0000-1000-8000-00805f9b34fb"),"BP-02 characteristic UUID");
