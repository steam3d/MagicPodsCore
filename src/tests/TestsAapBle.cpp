// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2025 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "TestsAapBle.h"
#include "device/capabilities/aap/AppAnimationCapability.h"
#include "device/capabilities/aap/AapHighResolutionMicrophoneCapability.h"
#include "device/capabilities/aap/ExternalHighResolutionMicrophoneCapability.h"
#include "device/capabilities/aap/AapCustomEqCapability.h"
#include "device/capabilities/aap/AapStemControlCapability.h"
#include "sdk/aap/enums/AapModelIds.h"
#include "sdk/aap/setters/AapSetCustomEq.h"
#include "sdk/aap/setters/AapSetAncOffMode.h"
#include "sdk/aap/setters/AapSetDigitalCrown.h"
#include "sdk/aap/setters/AapSetHearingProtection.h"
#include "sdk/aap/setters/AapSetOptimizedCharge.h"
#include "sdk/aap/setters/AapSetSleepDetection.h"
#include "sdk/aap/setters/AapSetMicrophoneOff.h"
#include "sdk/aap/setters/AapSetMicrophoneOn.h"
#include "sdk/aap/setters/AapSetPressAndHoldAirPodMode.h"
#include "sdk/aap/setters/AapSetPressAndHoldAirPodModeAnc.h"
#include "sdk/aap/setters/AapSetStemControl.h"
#include "sdk/aap/watchers/AapCustomEqWatcher.h"
#include "sdk/aap/watchers/AapHearingProtectionStrengthWatcher.h"
#include "sdk/aap/watchers/AapHearingProtectionWatcher.h"
#include "sdk/aap/watchers/AapMicrophoneWatcher.h"
#include "sdk/aap/watchers/AapOptimizedChargeWatcher.h"
#include "sdk/aap/watchers/AapPressAndHoldAirPodModeWatcher.h"
#include "sdk/aap/watchers/AapSleepDetectionWatcher.h"
#include "sdk/aap/watchers/AapStemControlStateWatcher.h"
#include "StringUtils.h"
#include "Logger.h"
#include <cstring>
#include <optional>
#include <string>

using namespace MagicPodsCore;

TestsAapBle::TestsAapBle()
{
    std::string enc = "";

    Test("TestAirPodsMaxInEar_utp_22", TestAirPodsMaxInEar_utp_22());
    Test("TestAirPodsMaxPopupAnimation", TestAirPodsMaxPopupAnimation());
    Test("TestAirPods2_utp_53", TestAirPods2_utp_53());
    Test("TestAirPods2_utp_33", TestAirPods2_utp_33());
    Test("TestBeatsSolo4", TestBeatsSolo4());
    Test("TestBeatsSoloBuds", TestBeatsSoloBuds());
    Test("TestPowerBeatsPro2", TestPowerBeatsPro2());
    Test("TestBeatsStudioBudsPlus", TestBeatsStudioBudsPlus());
    Test("TestBeatsStudioPro", TestBeatsStudioPro());
    Test("TestPowerBeatsPro", TestPowerBeatsPro());
    Test("TestPowerBeats4", TestPowerBeats4());
    Test("TestPrivateAirPods2_1", TestPrivateAirPods2_1(enc));
    Test("TestPrivateAirPods2_2", TestPrivateAirPods2_2(enc));
    Test("TestPrivateAirPods2_3", TestPrivateAirPods2_3(enc));
    Test("TestPrivateAirPods2_4", TestPrivateAirPods2_4(enc));
    Test("TestPrivateAirPods2_5", TestPrivateAirPods2_5(enc));
    Test("TestPrivateAirPods2_6", TestPrivateAirPods2_6(enc));
    Test("TestPrivateAirPods2_7", TestPrivateAirPods2_7(enc));
    Test("TestPrivateAirPods2_8", TestPrivateAirPods2_8(enc));
    Test("TestMicrophoneWatcherDemux", TestMicrophoneWatcherDemux());
    Test("TestMicrophoneWatcherRejectsTruncatedFrame", TestMicrophoneWatcherRejectsTruncatedFrame());
    Test("TestMicrophoneStreamRequests", TestMicrophoneStreamRequests());
    Test("TestHighResolutionMicrophoneSupport", TestHighResolutionMicrophoneSupport());
    Test("TestExternalMicrophoneIgnoresWrites", TestExternalMicrophoneIgnoresWrites());
    Test("TestCustomEqPacket", TestCustomEqPacket());    
    Test("TestHearingProtectionPackets", TestHearingProtectionPackets());
    Test("TestHearingProtectionWatcher", TestHearingProtectionWatcher());
    Test("TestHearingProtectionStrengthWatcher", TestHearingProtectionStrengthWatcher());
    Test("TestOptimizedChargePackets", TestOptimizedChargePackets());
    Test("TestSleepDetectionPackets", TestSleepDetectionPackets());
    Test("TestAncOffModePackets", TestAncOffModePackets());
    Test("TestDigitalCrownPackets", TestDigitalCrownPackets());
    Test("TestPressAndHoldAirPodMode", TestPressAndHoldAirPodMode());
    Test("TestPressAndHoldAirPodModeWatcher", TestPressAndHoldAirPodModeWatcher());
    Test("TestPressAndHoldAirPodModeAnc", TestPressAndHoldAirPodModeAnc());
    Test("TestStemControlPackets", TestStemControlPackets());
}

bool TestsAapBle::TestMicrophoneWatcherDemux()
{
    std::vector<unsigned char> packet(22, 0);
    packet[0] = 0x04;
    packet[2] = 0x04;
    packet[4] = 0x58;
    packet[6] = 0x01;
    packet.insert(packet.end(), {0x01, 0x02, 0x03, 0x04, 0x03, 0xAA, 0xBB, 0xCC});
    packet.insert(packet.end(), {0x05, 0x06, 0x07, 0x08, 0x02, 0xDD, 0xEE});

    AapMicrophoneWatcher watcher{};
    AapMicrophoneWatcher::AudioFrames receivedFrames{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&receivedFrames, &eventCount](size_t, const AapMicrophoneWatcher::AudioFrames& frames)
        {
            receivedFrames = frames;
            ++eventCount;
        });

    watcher.ProcessResponse(packet);
    watcher.ProcessResponse(std::vector<unsigned char>{0x04, 0x00});
    watcher.GetEvent().Unsubscribe(eventId);

    return eventCount == 1 &&
           receivedFrames == AapMicrophoneWatcher::AudioFrames{
               {0xAA, 0xBB, 0xCC},
               {0xDD, 0xEE}
           };
}

bool TestsAapBle::TestMicrophoneWatcherRejectsTruncatedFrame()
{
    std::vector<unsigned char> packet(22, 0);
    packet[0] = 0x04;
    packet[2] = 0x04;
    packet[4] = 0x58;
    packet[6] = 0x01;
    packet.insert(packet.end(), {0x01, 0x02, 0x03, 0x04, 0x04, 0xAA, 0xBB});

    AapMicrophoneWatcher watcher{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&eventCount](size_t, const AapMicrophoneWatcher::AudioFrames&)
        {
            ++eventCount;
        });

    watcher.ProcessResponse(packet);
    watcher.GetEvent().Unsubscribe(eventId);

    return AapMicrophoneWatcher::IsAudioPacket(packet) && eventCount == 0;
}

bool TestsAapBle::TestMicrophoneStreamRequests()
{
    const std::vector<unsigned char> expectedStart{
        0x04, 0x00, 0x04, 0x00, 0x58, 0x00, 0x00, 0x00, 0x09, 0x00,
        0x00, 0x01, 0x82, 0x00, 0x00, 0x00, 0x04, 0x96, 0x00
    };
    const std::vector<unsigned char> expectedStop{
        0x04, 0x00, 0x04, 0x00, 0x58, 0x00, 0x00, 0x00, 0x02, 0x00, 0x03, 0x01
    };

    return AapSetMicrophoneOn{}.Request() == expectedStart &&
           AapSetMicrophoneOff{}.Request() == expectedStop;
}

bool TestsAapBle::TestHighResolutionMicrophoneSupport()
{
    return AapHighResolutionMicrophoneCapability::IsSupported(
               static_cast<unsigned short>(AapModelIds::airpods5)) &&
           !AapHighResolutionMicrophoneCapability::IsSupported(
               static_cast<unsigned short>(AapModelIds::beatssolo4));
}

bool TestsAapBle::TestExternalMicrophoneIgnoresWrites()
{
    ExternalHighResolutionMicrophoneCapability external;
    const nlohmann::json expected = {{"highResolutionMicrophone", {{"external", true}, {"readonly", true}}}};
    if (external.GetAsJson() != expected)
        return false;
    external.SetFromJson({{"highResolutionMicrophone", {{"selected", true}}}});
    external.SetFromJson({{"highResolutionMicrophone", {{"selected", false}, {"external", false}}}});
    return external.GetAsJson() == expected;
}

bool TestsAapBle::TestCustomEqPacket()
{
    const AapCustomEq expected{
        AapCustomEqState::Enabled,
        25,
        50,
        75
    };
    const std::vector<unsigned char> expectedPacket{
        0x04, 0x00, 0x04, 0x00, 0x63, 0x00,
        0x05, 0x00, 0x01, 0x02, 0x19, 0x32, 0x4b
    };

    AapCustomEqWatcher watcher{};
    AapCustomEq received{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&received, &eventCount](size_t, AapCustomEq customEq)
        {
            received = customEq;
            ++eventCount;
        });

    watcher.ProcessResponse(expectedPacket);
    watcher.ProcessResponse(std::vector<unsigned char>{0x04, 0x00, 0x04, 0x00, 0x63});
    watcher.GetEvent().Unsubscribe(eventId);

    return AapSetCustomEq(expected).Request() == expectedPacket &&
           eventCount == 1 &&
           received.AreStatesEqual(expected);
}

bool TestsAapBle::TestHearingProtectionPackets()
{
    const std::vector<unsigned char> expectedEnabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x01, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedDisabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x02, 0x00, 0x00, 0x00
    };

    return AapSetHearingProtection(AapHearingProtectionMode::On).Request() == expectedEnabled &&
           AapSetHearingProtection(AapHearingProtectionMode::Off).Request() == expectedDisabled;
}

bool TestsAapBle::TestHearingProtectionWatcher()
{
    AapHearingProtectionWatcher protectionWatcher{};
    std::vector<AapHearingProtectionMode> receivedModes{};
    const size_t modeEventId = protectionWatcher.GetEvent().Subscribe(
        [&receivedModes](size_t, AapHearingProtectionMode mode)
        {
            receivedModes.push_back(mode);
        });

    protectionWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x00, 0x00, 0x00, 0x00});
    protectionWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x01, 0x00, 0x00, 0x00});
    protectionWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x02, 0x00, 0x00, 0x00});
    protectionWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37, 0x03, 0x00, 0x00, 0x00});
    protectionWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x37});
    protectionWatcher.GetEvent().Unsubscribe(modeEventId);

    return receivedModes == std::vector<AapHearingProtectionMode>{
        AapHearingProtectionMode::Unknown,
        AapHearingProtectionMode::On,
        AapHearingProtectionMode::Off
    };
}

bool TestsAapBle::TestHearingProtectionStrengthWatcher()
{
    AapHearingProtectionStrengthWatcher strengthWatcher{};
    std::vector<unsigned char> receivedStrengths{};
    const size_t strengthEventId = strengthWatcher.GetEvent().Subscribe(
        [&receivedStrengths](size_t, unsigned char strength)
        {
            receivedStrengths.push_back(strength);
        });

    strengthWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x38, 0x52, 0x00, 0x00, 0x00});
    strengthWatcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x38});
    strengthWatcher.GetEvent().Unsubscribe(strengthEventId);

    return receivedStrengths == std::vector<unsigned char>{82};
}

bool TestsAapBle::TestOptimizedChargePackets()
{
    const std::vector<unsigned char> expectedEnabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x3b, 0x01, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedDisabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x3b, 0x02, 0x00, 0x00, 0x00
    };

    AapOptimizedChargeWatcher watcher{};
    AapOptimizedChargeMode receivedMode{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&receivedMode, &eventCount](size_t, AapOptimizedChargeMode mode)
        {
            receivedMode = mode;
            ++eventCount;
        });

    watcher.ProcessResponse(expectedDisabled);
    watcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x3b, 0x00, 0x00, 0x00, 0x00});
    watcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x3b});
    watcher.GetEvent().Unsubscribe(eventId);

    return AapSetOptimizedCharge(AapOptimizedChargeMode::On).Request() == expectedEnabled &&
           AapSetOptimizedCharge(AapOptimizedChargeMode::Off).Request() == expectedDisabled &&
           eventCount == 1 &&
           receivedMode == AapOptimizedChargeMode::Off;
}

bool TestsAapBle::TestSleepDetectionPackets()
{
    const std::vector<unsigned char> expectedEnabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x35, 0x01, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedDisabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x35, 0x02, 0x00, 0x00, 0x00
    };

    AapSleepDetectionWatcher watcher{};
    AapSleepDetectionMode receivedMode{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&receivedMode, &eventCount](size_t, AapSleepDetectionMode mode)
        {
            receivedMode = mode;
            ++eventCount;
        });

    watcher.ProcessResponse(expectedDisabled);
    watcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x35, 0x00, 0x00, 0x00, 0x00});
    watcher.ProcessResponse(
        {0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x35});
    watcher.GetEvent().Unsubscribe(eventId);

    return AapSetSleepDetection(AapSleepDetectionMode::On).Request() == expectedEnabled &&
           AapSetSleepDetection(AapSleepDetectionMode::Off).Request() == expectedDisabled &&
           eventCount == 1 &&
           receivedMode == AapSleepDetectionMode::Off;
}

bool TestsAapBle::TestAncOffModePackets()
{
    const std::vector<unsigned char> expectedEnabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x34, 0x01, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedDisabled{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x34, 0x02, 0x00, 0x00, 0x00
    };

    return AapSetAncOffMode(AapAncOffMode::Enabled).Request() == expectedEnabled &&
           AapSetAncOffMode(AapAncOffMode::Disabled).Request() == expectedDisabled;
}

bool TestsAapBle::TestDigitalCrownPackets()
{
    const std::vector<unsigned char> expectedBackToFront{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x1c, 0x01, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedFrontToBack{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x1c, 0x02, 0x00, 0x00, 0x00
    };

    return AapSetDigitalCrown(AapDigitalCrownMode::BackToFront).Request() == expectedBackToFront &&
           AapSetDigitalCrown(AapDigitalCrownMode::FrontToBack).Request() == expectedFrontToBack;
}

bool TestsAapBle::TestPressAndHoldAirPodMode()
{
    const std::vector<unsigned char> expectedPacket{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x16, 0x05, 0x05, 0x07, 0x06
    };

    const auto standardState = AapPressAndHoldAirPodModeState::Create(0x05, 0x05, 0x07, 0x06);
    const auto volumeState = AapPressAndHoldAirPodModeState::Create(0x07, 0x06, 0x05, 0x05);
    if (!standardState.has_value() || !volumeState.has_value())
        return false;

    const auto volumeToStandard = volumeState->SetRight(0x05);
    const auto standardToVolume = standardState->SetLeft(0x07);
    const auto invalidState = AapPressAndHoldAirPodModeState::Create(0x05, 0x05, 0x07, 0x07);

    return AapSetPressAndHoldAirPodMode(standardState.value()).Request() == expectedPacket &&
           volumeToStandard == standardState.value() &&
           standardToVolume == AapPressAndHoldAirPodModeState::Create(0x06, 0x07, 0x05, 0x05).value() &&
           !invalidState.has_value();
}

bool TestsAapBle::TestPressAndHoldAirPodModeWatcher()
{
    AapPressAndHoldAirPodModeWatcher watcher{};
    std::optional<AapPressAndHoldAirPodModeState> receivedState{};
    size_t eventCount = 0;
    const size_t eventId = watcher.GetEvent().Subscribe(
        [&receivedState, &eventCount](size_t, const AapPressAndHoldAirPodModeState& state)
        {
            receivedState = state;
            ++eventCount;
        });

    watcher.ProcessResponse({
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x16, 0x05, 0x05, 0x07, 0x06
    });
    watcher.ProcessResponse({
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x16, 0x05, 0x05, 0x07, 0x00
    });
    watcher.ProcessResponse({0x04, 0x00, 0x04});
    watcher.GetEvent().Unsubscribe(eventId);

    return eventCount == 1 &&
           receivedState == AapPressAndHoldAirPodModeState::Create(0x05, 0x05, 0x07, 0x06);
}

bool TestsAapBle::TestPressAndHoldAirPodModeAnc()
{
    const std::vector<unsigned char> expectedPacket{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x1a, 0x0f, 0x00, 0x00, 0x00
    };

    return AapSetPressAndHoldAirPodModeAnc(0x0f).Request() == expectedPacket;
}

bool TestsAapBle::TestStemControlPackets()
{
    const std::vector<unsigned char> expectedConfig{
        0x04, 0x00, 0x04, 0x00, 0x09, 0x00, 0x39, 0x0b, 0x00, 0x00, 0x00
    };
    const std::vector<unsigned char> expectedState{
        0x04, 0x00, 0x04, 0x00, 0x19, 0x00, 0x06, 0x02
    };

    AapStemControlStateWatcher stateWatcher{};
    AapStemControlState receivedState{};
    size_t stateEventCount = 0;
    const size_t stateEventId = stateWatcher.GetEvent().Subscribe(
        [&receivedState, &stateEventCount](size_t, AapStemControlState state)
        {
            receivedState = state;
            ++stateEventCount;
        });

    stateWatcher.ProcessResponse(expectedState);
    stateWatcher.ProcessResponse(expectedState);
    stateWatcher.ProcessResponse(std::vector<unsigned char>{0x04, 0x00, 0x04, 0x00, 0x19, 0x00, 0x06});
    stateWatcher.ProcessResponse(std::vector<unsigned char>{0x04, 0x00, 0x04, 0x00, 0x19, 0x00, 0x04, 0x02});

    stateWatcher.GetEvent().Unsubscribe(stateEventId);

    return AapSetStemControl(0x0b).Request() == expectedConfig &&
           stateEventCount == 2 &&
           receivedState.Press == AapStemControlPress::DoublePress &&
           receivedState.Bud == AapStemControlBud::Right;
}

bool TestsAapBle::TestAirPodsMaxInEar_utp_22()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x0f;
    expected.model = AapModelIds::airpodsmax;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Single,
        DeviceBatteryStatus::Connected,
        50,
        false);

    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010a20220580000f45e80d9bb8e51897326a99455bb1cff367"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestAirPodsMaxPopupAnimation()
{
    bleData expected;
    expected.animation = true;
    expected.color = 0x0f;
    expected.model = AapModelIds::airpodsmax;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Single,
        DeviceBatteryStatus::Connected,
        40,
        false);

    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010a20020480820f400185c65a0aff9097826bd7c542e1cc55"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestAirPods2_utp_53()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        90,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        60,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2053a9960200050185c65a0aff9097826bd7c542e1cc55"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestAirPods2_utp_33()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        90,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        60,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f20339aa60100050185c65a0aff9097826bd7c542e1cc55"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestBeatsSolo4()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::beatssolo4;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Single,
        DeviceBatteryStatus::Connected,
        90,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("07190125200009800400041ed3edebd0bc052b11618fc29f861d8a"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestBeatsSoloBuds()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x03;
    expected.model = AapModelIds::beatssolobuds;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        90,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        80,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("071901262033898001030496bfb2c5f7b2365d80676c748ebcda28"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPowerBeatsPro2()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x01;
    expected.model = AapModelIds::powerbeatspro2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        90,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719011d20019a8f02010489f29d3a59d0fb608af4215871356c34"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestBeatsStudioBudsPlus()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::beatsstudiobudsplus;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        10,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("07190116203cfa01060000db15f83d01f00da7fa30b667a1313ecd"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestBeatsStudioPro()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x01;
    expected.model = AapModelIds::beatsstudiopro;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Single,
        DeviceBatteryStatus::Connected,
        60,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719011720000600010100eb63a515bf0f416a06574cf37bc55a22"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPowerBeatsPro()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x1f;
    expected.model = AapModelIds::powerbeatspro;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        50,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010b2013aaa5011f255b2524f9b6d960d3b047ff447133b345"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPowerBeats4()
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x01;
    expected.model = AapModelIds::powerbeats4;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Single,
        DeviceBatteryStatus::Connected,
        70,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010d20000780050105d8c07399be0547113083d7b84bde576e"), static_cast<unsigned short>(expected.model));
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_1(const std::string &enc)
{
    // extract private failed
    bleData expected;
    expected.animation = true;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        70,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2075aab7010000fc5e182d7502ec13733292d933061b3c"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_2(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        100,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        72,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2071aa9709000439e77f8663dcc46c531ef4f2869e1473"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_3(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        72,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f20719a9709000418b9477e7df5caab57f7bdfc05bad3c4"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_4(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2000f98f010004a8d828263f10af19a01375e3cac56acc"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_5(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        99,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        72,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f205199970a00044ab2fd1614bc36a17df1b5a22a5556e6"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_6(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2021f98f0100042ac1d294f37c7b5f596ebd6876a5c2c6"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_7(const std::string &enc)
{
    bleData expected;
    expected.animation = false;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        99,
        false);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Disconnected,
        0,
        false);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2021998f0100044f8e71ff6d69604976eb7eb8cc959e59"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

bool TestsAapBle::TestPrivateAirPods2_8(const std::string &enc)
{
    bleData expected;
    expected.animation = true;
    expected.color = 0x00;
    expected.model = AapModelIds::airpods2;
    expected.batteryData.emplace_back(
        DeviceBatteryType::Left,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Right,
        DeviceBatteryStatus::Connected,
        100,
        true);
    expected.batteryData.emplace_back(
        DeviceBatteryType::Case,
        DeviceBatteryStatus::Connected,
        71,
        true);
    std::optional<bleData> actual = AppAnimationCapability::ParseBle(StringUtils::HexStringToBytes("0719010f2055aaf701000474a70931b203722fe2d40dda81d0e64c"), static_cast<unsigned short>(expected.model), enc);
    return (actual.has_value() && actual.value() == expected);
}

void TestsAapBle::Test(const char *name, bool b)
{
    int spaceCount = 50 - std::strlen(name);
    std::string space = "";
    for (int i = 0; i < spaceCount; i++)
    {
        space += " ";
    }

    if (b)
    {
        Logger::Debug("%s%s: PASS", name, space.c_str());
    }
    else
    {
        Logger::Debug("%s%s: FAIL", name, space.c_str());
    }
}
