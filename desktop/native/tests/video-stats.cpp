#include "streaming/video/ffmpeg-renderers/pacer/pacer.h"
#include "streaming/video/bridgestats.h"
#include "streaming/video/bridgevideoguard.h"
#include "streaming/video/renderintervals.h"
#include "streaming/streamutils.h"
#include <QtTest>
#include <atomic>
#include <thread>

// Isolate the real Pacer from a display/GPU. Frame ownership, bounded queues,
// render callbacks and concurrent statistics collection are production code.
int StreamUtils::getDisplayRefreshRate(SDL_Window*) { return 60; }
class Renderer : public IFFmpegRenderer {
public:
    Renderer() : IFFmpegRenderer(RendererType::Unknown) {}
    bool initialize(PDECODER_PARAMETERS) override { return true; }
    bool prepareDecoderContext(AVCodecContext*, AVDictionary**) override { return true; }
    bool isRenderThreadSupported() override { return false; }
    int getRendererAttributes() override { return RENDERER_ATTRIBUTE_NO_BUFFERING; }
    void renderFrame(AVFrame* frame) override { ++rendered; lastFrame = frame->pts; }
    uint64_t rendered = 0;
    int64_t lastFrame = -1;
};
static AVFrame* frame(int index) {
    auto *value = av_frame_alloc();
    if (!value) qFatal("Unable to allocate test frame");
    value->pkt_dts = LiGetMicroseconds();value->pts = index;
    return value;
}
class VideoStatsTests final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QCOMPARE(SDL_Init(SDL_INIT_EVENTS), 0); }
    void cleanupTestCase() { SDL_Quit(); }
    void capacityDropsAndRenderDropsAreCountedExactlyOnce() {
        Renderer renderer;Pacer pacer(&renderer);QVERIFY(pacer.initialize(nullptr,60,false));
        for (int i=0;i<10;++i) pacer.submitFrame(frame(i));
        const auto full=pacer.takeStatistics();QCOMPARE(full.pacerDroppedFrames,uint32_t(7));QCOMPARE(full.renderedFrames,uint32_t(0));
        QCOMPARE(pacer.takeStatistics().pacerDroppedFrames,uint32_t(0));
        pacer.renderOnMainThread();QCOMPARE(renderer.lastFrame,int64_t(7));
        const auto catchup=pacer.takeStatistics();QCOMPARE(catchup.renderedFrames,uint32_t(1));QCOMPARE(catchup.pacerDroppedFrames,uint32_t(1));
        pacer.renderOnMainThread();QCOMPARE(renderer.lastFrame,int64_t(9));
        const auto tail=pacer.takeStatistics();QCOMPARE(tail.renderedFrames,uint32_t(1));QCOMPARE(tail.pacerDroppedFrames,uint32_t(0));
        QCOMPARE(full.pacerDroppedFrames+catchup.pacerDroppedFrames+tail.renderedFrames+catchup.renderedFrames,uint32_t(10));
        const auto empty=pacer.takeStatistics();QCOMPARE(empty.renderedFrames,uint32_t(0));QCOMPARE(empty.totalPacerTimeUs,uint64_t(0));
    }
    void concurrentWindowsConserveCompletedFrames() {
        Renderer renderer;Pacer pacer(&renderer);QVERIFY(pacer.initialize(nullptr,60,false));
        constexpr uint32_t count=4000;std::atomic<bool> produced{false},finished{false};
        std::thread producer([&]{for(uint32_t i=0;i<count;++i){pacer.submitFrame(frame(int(i)));if(i%17==0)std::this_thread::yield();}produced=true;});
        std::thread render([&]{while(!produced.load()){pacer.renderOnMainThread();std::this_thread::yield();}for(int i=0;i<4;++i)pacer.renderOnMainThread();finished=true;});
        uint64_t rendered=0,dropped=0,intervals=0;
        while(!finished.load()) {const auto sample=pacer.takeStatistics();rendered+=sample.renderedFrames;dropped+=sample.pacerDroppedFrames;intervals+=sample.renderIntervalSamples;std::this_thread::yield();}
        producer.join();render.join();const auto last=pacer.takeStatistics();rendered+=last.renderedFrames;dropped+=last.pacerDroppedFrames;intervals+=last.renderIntervalSamples;
        QCOMPARE(rendered,renderer.rendered);QCOMPARE(rendered+dropped,uint64_t(count));
        QCOMPARE(intervals,rendered-1);
        QCOMPARE(pacer.takeStatistics().renderedFrames,uint32_t(0));
    }
    void stopKeepsCompletedTailAvailableExactlyOnce() {
        Renderer renderer;Pacer pacer(&renderer);QVERIFY(pacer.initialize(nullptr,60,false));
        pacer.submitFrame(frame(0));pacer.renderOnMainThread();pacer.stop();pacer.stop();
        QCOMPARE(pacer.takeStatistics().renderedFrames,uint32_t(1));QCOMPARE(pacer.takeStatistics().renderedFrames,uint32_t(0));
    }
    void dedicatedRendererStopJoinsInFlightRenderAndIdleWaiter() {
        class ThreadedRenderer final : public Renderer {
        public:
            bool isRenderThreadSupported() override { return true; }
            void renderFrame(AVFrame* value) override { entered=true;SDL_Delay(20);Renderer::renderFrame(value); }
            std::atomic<bool> entered{false};
        } renderer;
        Pacer pacer(&renderer);QVERIFY(pacer.initialize(nullptr,60,false));pacer.submitFrame(frame(0));
        QTRY_VERIFY_WITH_TIMEOUT(renderer.entered.load(),1000);pacer.stop();
        QCOMPARE(pacer.takeStatistics().renderedFrames,uint32_t(1));
        for(int iteration=0;iteration<100;++iteration) {
            ThreadedRenderer idle;Pacer idlePacer(&idle);QVERIFY(idlePacer.initialize(nullptr,60,false));idlePacer.stop();
        }
    }
    void videoGuardArmsOnRenderAndRefreshesOnlyOnNewDecode() {
        BridgeVideoGuard guard;guard.decoded(1000000);
        QVERIFY(!guard.expired(12000000)); // no presented frame yet
        guard.rendered();QVERIFY(!guard.expired(5999999));QVERIFY(guard.expired(6000000));
        guard.rendered();QVERIFY(guard.expired(6000001)); // repeating a render cannot hide a stall
        guard.decoded(6000001);QVERIFY(!guard.expired(9000001)); // existing three-second recovery
        QVERIFY(!guard.expired(6000000)); // concurrent newer decode, sampled clock is earlier
        QVERIFY(guard.expired(11000001));
    }
    void firstRenderArmsEvenWithoutAnotherDecodeOrStatisticsWindow() {
        BridgeVideoGuard guard;guard.decoded(1000000);Renderer renderer;
        Pacer pacer(&renderer,[&]{guard.rendered();});QVERIFY(pacer.initialize(nullptr,60,false));
        QVERIFY(!guard.expired(7000000));pacer.submitFrame(frame(0));pacer.renderOnMainThread();
        QVERIFY(guard.expired(7000000)); // no takeStatistics() or new DU needed
    }
    void intervalWindowBoundaryRetainsPreviousRenderAndResetExcludesFirst() {
        VIDEO_STATS first{},second{};uint64_t last=0;
        recordRenderReturn(first,last,1000000);QCOMPARE(first.renderIntervalSamples,uint32_t(0));
        recordRenderReturn(first,last,1016600);QCOMPARE(first.renderIntervalHistogram[33],uint32_t(1));
        recordRenderReturn(second,last,1033200);QCOMPARE(second.renderIntervalHistogram[33],uint32_t(1));
        QCOMPARE(second.renderIntervalSamples,uint32_t(1));
        uint64_t newPacer=0;recordRenderReturn(second,newPacer,9000000);QCOMPARE(second.renderIntervalSamples,uint32_t(1));
        Renderer renderer;Pacer pacer(&renderer);QVERIFY(pacer.initialize(nullptr,60,false));
        pacer.submitFrame(frame(0));pacer.renderOnMainThread();QCOMPARE(pacer.takeStatistics().renderIntervalSamples,uint32_t(0));
        pacer.submitFrame(frame(1));pacer.renderOnMainThread();QCOMPARE(pacer.takeStatistics().renderIntervalSamples,uint32_t(1));
    }
    void mergedHistogramUsesAllWindowsAndReportsQuantileUpperBounds() {
        VIDEO_STATS first{},second{},total{};uint64_t last=1000000;
        for(int i=0;i<90;++i){last+=16000;first.renderIntervalHistogram[32]++;first.renderIntervalSamples++;}
        first.maxRenderIntervalUs=16000;
        for(int i=0;i<10;++i){last+=20000;second.renderIntervalHistogram[40]++;second.renderIntervalSamples++;}
        second.maxRenderIntervalUs=20000;addRenderIntervals(first,total);addRenderIntervals(second,total);
        const auto metrics=bridgeRenderIntervals(total);QCOMPARE(metrics["samples"].toInt(),100);
        QCOMPARE(metrics["p95_upper_ms"].toDouble(),20.5);QCOMPARE(metrics["p99_upper_ms"].toDouble(),20.5);
        QCOMPARE(metrics["max_ms"].toDouble(),20.0);QCOMPARE(metrics["buckets"].toArray().size(),256);
    }
    void histogramOverflowKeepsExactMaximumWithoutInventingQuantile() {
        VIDEO_STATS stats{};uint64_t last=1000000;
        recordRenderReturn(stats,last,1127999);QCOMPARE(stats.renderIntervalHistogram[255],uint32_t(1));
        recordRenderReturn(stats,last,1255999);QCOMPARE(stats.renderIntervalOverflow,uint32_t(1));
        recordRenderReturn(stats,last,6255999);QCOMPARE(stats.renderIntervalOverflow,uint32_t(2));
        const auto metrics=bridgeRenderIntervals(stats);QCOMPARE(metrics["samples"].toInt(),3);
        QVERIFY(metrics["p95_upper_ms"].isNull());QVERIFY(metrics["p99_upper_ms"].isNull());
        QCOMPARE(metrics["max_ms"].toDouble(),5000.0);
        QVERIFY(bridgeRenderIntervals({})["max_ms"].isNull());
    }
    void unknownTimingsRemainNullAndCountersRemainZero() {
        const auto object=bridgePipelineStatistics({},1);
        for(const auto *key: {"reassembly_mean_ms","decode_queue_and_decode_mean_ms","pacer_queue_mean_ms","render_call_mean_ms",
                             "host_processing_mean_ms","host_processing_min_ms","host_processing_max_ms","rtt_ms","rtt_variance_ms"})
            QVERIFY2(object[key].isNull(),key);
        QCOMPARE(object["received_frames"].toInt(),0);QCOMPARE(object["sample_sequence"].toInt(),1);
    }
    void denominatorsUseStageSamplesAndHostTenthsOfMilliseconds() {
        VIDEO_STATS stats{};stats.receivedFrames=4;stats.decodedFrames=3;stats.framesWithDecodeLatency=2;stats.renderedFrames=1;
        stats.totalFrames=6;stats.networkDroppedFrames=2;stats.pacerDroppedFrames=2;
        stats.totalReassemblyTimeUs=2000;stats.totalDecodeTimeUs=8000;stats.totalPacerTimeUs=3000;stats.totalRenderTimeUs=1500;
        stats.framesWithHostProcessingLatency=2;stats.totalHostProcessingLatency=50;stats.minHostProcessingLatency=20;stats.maxHostProcessingLatency=30;
        stats.lastRtt=17;stats.lastRttVariance=4;
        const auto object=bridgePipelineStatistics(stats,2);
        QCOMPARE(object["sample_sequence"].toInt(),2);QCOMPARE(object["received_frames"].toInt(),4);QCOMPARE(object["expected_frames"].toInt(),6);
        QCOMPARE(object["reassembly_mean_ms"].toDouble(),0.5);QCOMPARE(object["decode_queue_and_decode_mean_ms"].toDouble(),4.0);
        QCOMPARE(object["pacer_queue_mean_ms"].toDouble(),3.0);QCOMPARE(object["render_call_mean_ms"].toDouble(),1.5);
        QCOMPARE(object["host_processing_mean_ms"].toDouble(),2.5);QCOMPARE(object["host_processing_min_ms"].toDouble(),2.0);
        QCOMPARE(object["host_processing_max_ms"].toDouble(),3.0);QCOMPARE(object["rtt_ms"].toInt(),17);QCOMPARE(object["rtt_variance_ms"].toInt(),4);
        QVERIFY(!object.contains("end_to_end_ms"));
    }
};
QTEST_GUILESS_MAIN(VideoStatsTests)
#include "video-stats.moc"
