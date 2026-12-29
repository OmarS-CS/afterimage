#include <gtest/gtest.h>

#include "sharpening_reference.hpp"

#include <cstring>
#include <iostream>

using namespace afterimage::qualification;
using afterimage::imaging::rommLuminance;

namespace {
    struct StudyImage {
        std::vector<LinearRgb> pixels;
        SharpenResult stats;
    };

    StudyImage run(const std::vector<LinearRgb>& input, int width, int height, SharpenSettings settings)
    {
        StudyImage result;
        result.pixels.resize(input.size());
        int next = 0;
        result.stats = sharpenRows(width,height,settings,
            [&](int y, LinearRgb* row, std::size_t n) {
                EXPECT_EQ(y,next++);
                std::copy_n(input.data()+std::size_t(y)*width,n,row);
            }, [&](int y, const LinearRgb*, const LinearRgb* output, std::size_t n) {
                std::copy_n(output,n,result.pixels.data()+std::size_t(y)*width);
            }, [] { return false; });
        EXPECT_TRUE(result.stats.complete);
        EXPECT_EQ(result.stats.rowsRead,height);
        EXPECT_EQ(result.stats.rowsWritten,height);
        return result;
    }

    double agreement(const std::vector<LinearRgb>& actual, const std::vector<LinearRgb>& reference)
    {
        EXPECT_EQ(actual.size(),reference.size());
        double maxError = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const auto a=actual[i], b=reference[i];
            const std::pair<float,float> values[] = {{a.red,b.red},{a.green,b.green},{a.blue,b.blue}};
            for (const auto& pair : values) {
                const double error=std::abs(double(pair.first)-pair.second);
                maxError=std::max(maxError,error);
                EXPECT_LE(error,3e-6*std::max(1.0,std::abs(double(pair.second))));
            }
        }
        return maxError;
    }

    LinearRgb gray(float value) { return {value,value,value}; }

    double rmsFrom(const std::vector<LinearRgb>& pixels,double center)
    {
        double sum=0;
        for(const auto p:pixels) {const double d=rommLuminance(p)-center;sum+=d*d;}
        return std::sqrt(sum/pixels.size());
    }
}

TEST(SharpeningQualification, DirectReferenceSignedHdrAndAllBoundaries)
{
    double maximum=0;
    for (const auto size : {std::pair<int,int>{1,1},{1,9},{11,1},{2,3},{7,5},{31,23}}) {
        const auto width=size.first,height=size.second;
        std::vector<LinearRgb> input(std::size_t(width)*height);
        for (int y=0;y<height;++y) for(int x=0;x<width;++x)
            input[std::size_t(y)*width+x]={float((x*7+y*3)%17-5)*.23f,
                float((x*5+y*11)%23-8)*.13f,float((x*3+y*13)%29-10)*.41f};
        for (int radius : {5,10,17,30}) for (auto halo : {SharpenHalo::Unrestricted,SharpenHalo::LocalFivePercent,SharpenHalo::SoftFivePercent})
            for (auto reconstruction : {SharpenReconstruction::Additive,SharpenReconstruction::BoundedChromaticity}) {
                const SharpenSettings settings{200,radius,3,halo,reconstruction};
                const auto actual=run(input,width,height,settings);
                maximum=std::max(maximum,agreement(actual.pixels,sharpeningReference(input,width,height,settings)));
                const auto repeated=run(input,width,height,settings);
                EXPECT_EQ(std::memcmp(actual.pixels.data(),repeated.pixels.data(),input.size()*sizeof(LinearRgb)),0);
                EXPECT_LE(actual.stats.scratchBytes, std::size_t(width)*(std::min(height,19)*28+12)+4096);
            }
    }
    std::cout<<"Sharpening direct 2D reference maximum absolute working-channel difference "<<maximum<<'\n';
}

TEST(SharpeningQualification, IdentityFlatFieldsAndInvalidInput)
{
    const auto nan=std::numeric_limits<float>::quiet_NaN();
    const std::vector<LinearRgb> special {{-0.f,2.f,-3.f},{nan,0.f,1.f}};
    const auto identity=run(special,2,1,{0,30,20});
    EXPECT_EQ(std::memcmp(special.data(),identity.pixels.data(),special.size()*sizeof(LinearRgb)),0);
    const std::vector<LinearRgb> flat(17*9,{-0.4f,2.1f,0.9f});
    const auto result=run(flat,17,9,{200,30,0});
    EXPECT_EQ(std::memcmp(flat.data(),result.pixels.data(),flat.size()*sizeof(LinearRgb)),0);
    EXPECT_THROW((void)run(special,2,1,{200,30,0}),std::runtime_error);
    for (const auto invalid:{SharpenSettings{-1,10,3},SharpenSettings{201,10,3},SharpenSettings{100,4,3},
            SharpenSettings{100,31,3},SharpenSettings{100,10,21}})
        EXPECT_THROW((void)run(flat,17,9,invalid),std::invalid_argument);
}

TEST(SharpeningQualification, StepImpulsePeriodicDetailAndNoise)
{
    constexpr int width=129,height=17;
    std::vector<LinearRgb> step(width*height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)step[y*width+x]=gray(x<64?.2f:.8f);
    const auto unrestricted=run(step,width,height,{200,20,0,SharpenHalo::Unrestricted});
    const auto limited=run(step,width,height,{200,20,0});
    const auto soft=run(step,width,height,{200,20,0,SharpenHalo::SoftFivePercent});
    EXPECT_GT(unrestricted.stats.maxOvershoot,.15);
    EXPECT_GT(unrestricted.stats.maxUndershoot,.15);
    EXPECT_LE(limited.stats.maxOvershoot,.03000001);
    EXPECT_LE(limited.stats.maxUndershoot,.03000001);
    EXPECT_GT(limited.stats.haloLimited,0u);
    EXPECT_LE(soft.stats.maxOvershoot,.03000001);
    EXPECT_LE(soft.stats.maxUndershoot,.03000001);
    EXPECT_FLOAT_EQ(soft.pixels[62].red,.2f);
    EXPECT_FLOAT_EQ(limited.pixels[62].red,.2f);
    EXPECT_FLOAT_EQ(limited.pixels[65].red,.8f);
    std::vector<LinearRgb> impulse(width*height,gray(.2f));
    impulse[8*width+64]=gray(1.2f);
    const auto unlimitedImpulse=run(impulse,width,height,{200,10,0,SharpenHalo::Unrestricted});
    const auto limitedImpulse=run(impulse,width,height,{200,10,0});
    EXPECT_GT(unlimitedImpulse.pixels[8*width+64].red,2.f);
    EXPECT_NEAR(limitedImpulse.pixels[8*width+64].red,1.25,2e-6);
    std::vector<LinearRgb> periodic(width*height),fineLine(width*height,gray(.2f));
    for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        periodic[y*width+x]=gray(float(.5+.075*std::sin(x*3.141592653589793/4)));
        if(x==64) fineLine[y*width+x]=gray(.65f);
    }
    const auto detail=run(periodic,width,height,{100,10,0});
    const auto softDetail=run(periodic,width,height,{100,10,0,SharpenHalo::SoftFivePercent});
    EXPECT_GT(rmsFrom(detail.pixels,.5),rmsFrom(periodic,.5)*1.04);
    EXPECT_GT(rmsFrom(softDetail.pixels,.5),rmsFrom(periodic,.5)*1.04);
    const auto line=run(fineLine,width,height,{100,10,0});
    EXPECT_GT(line.pixels[64].red,.65f);
    std::vector<LinearRgb> noise(width*height);
    std::uint32_t state=1;
    for(auto& p:noise) {state=state*1664525u+1013904223u;p=gray(.18f+(float(state>>16)/65535.f-.5f)*.016f);}
    const auto sharpenedNoise=run(noise,width,height,{200,10,0});
    const auto thresholdedNoise=run(noise,width,height,{200,10,6});
    const auto softNoise=run(noise,width,height,{200,10,6,SharpenHalo::SoftFivePercent});
    EXPECT_LT(rmsFrom(thresholdedNoise.pixels,.18),rmsFrom(sharpenedNoise.pixels,.18));
    std::cout<<"Sharpen step unbounded overshoot/undershoot "<<unrestricted.stats.maxOvershoot<<'/'<<unrestricted.stats.maxUndershoot
        <<" limited "<<limited.stats.maxOvershoot<<'/'<<limited.stats.maxUndershoot
        <<"; impulse peak unrestricted/limited "<<unlimitedImpulse.pixels[8*width+64].red<<'/'<<limitedImpulse.pixels[8*width+64].red
        <<"; soft overshoot/undershoot "<<soft.stats.maxOvershoot<<'/'<<soft.stats.maxUndershoot
        <<"; periodic RMS gain hard/soft "<<rmsFrom(detail.pixels,.5)/rmsFrom(periodic,.5)<<'/'<<rmsFrom(softDetail.pixels,.5)/rmsFrom(periodic,.5)
        <<"; noise RMS original/threshold0/threshold.006/soft.006 "<<rmsFrom(noise,.18)<<'/'<<rmsFrom(sharpenedNoise.pixels,.18)<<'/'<<rmsFrom(thresholdedNoise.pixels,.18)<<'/'<<rmsFrom(softNoise.pixels,.18)<<'\n';
}

TEST(SharpeningQualification, ChromaPreservationAndNearZeroLuminance)
{
    const LinearRgb color {.7f,.2f,-.1f};
    const double y=rommLuminance(color);
    SharpenResult stats;
    const auto added=reconstructSharpened(color,y,y*1.3,SharpenReconstruction::Additive,stats);
    const auto scaled=reconstructSharpened(color,y,y*1.3,SharpenReconstruction::BoundedChromaticity,stats);
    EXPECT_NEAR(added.red-added.green,color.red-color.green,2e-6);
    EXPECT_NEAR(scaled.red,color.red*1.3,2e-6);
    EXPECT_NEAR(scaled.green,color.green*1.3,2e-6);
    EXPECT_NEAR(scaled.blue,color.blue*1.3,2e-6);
    EXPECT_NEAR(rommLuminance(scaled),y*1.3,2e-6);
    const auto bounded=reconstructSharpened(color,y,y*4,SharpenReconstruction::BoundedChromaticity,stats);
    EXPECT_EQ(stats.boundedGain,1u);
    EXPECT_NEAR(bounded.red-bounded.green,2*(color.red-color.green),2e-6);
    EXPECT_NEAR(rommLuminance(bounded),y*4,2e-6);
    EXPECT_GT(bounded.red,1.f);
    const LinearRgb nearZero {1.f,-.40468f,-.5f};
    const double nearY=rommLuminance(nearZero);
    const auto safe=reconstructSharpened(nearZero,nearY,0.02,SharpenReconstruction::BoundedChromaticity,stats);
    EXPECT_NEAR(rommLuminance(safe),.02,2e-6);
    EXPECT_LT(std::abs(safe.red),3.0);
    const auto negative=reconstructSharpened(gray(-.2f),-.2,-.4,SharpenReconstruction::BoundedChromaticity,stats);
    EXPECT_FLOAT_EQ(negative.red,-.4f);
    EXPECT_FLOAT_EQ(negative.red,negative.green);
}

TEST(SharpeningQualification, CompositionBoundaryAndCancellation)
{
    constexpr int width=75,height=41;
    std::vector<LinearRgb> input(width*height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)input[y*width+x]=gray(x<20?.0f:float(.2+x*.007));
    const SharpenSettings settings{180,30,0,SharpenHalo::Unrestricted};
    const auto full=run(input,width,height,settings);
    // A viewport consumes only desired output coordinates of full-composition rows.
    std::vector<LinearRgb> viewport;
    const auto streamed=sharpenRows(width,height,settings,
        [&](int y,LinearRgb* row,std::size_t n){std::copy_n(input.data()+y*width,n,row);},
        [&](int y,const LinearRgb*,const LinearRgb* row,std::size_t){if(y>=5&&y<18)viewport.insert(viewport.end(),row+20,row+37);},
        []{return false;});
    ASSERT_TRUE(streamed.complete);
    std::vector<LinearRgb> referenceViewport,croppedInput;
    for(int y=5;y<18;++y) {
        referenceViewport.insert(referenceViewport.end(),full.pixels.begin()+y*width+20,full.pixels.begin()+y*width+37);
        croppedInput.insert(croppedInput.end(),input.begin()+y*width+20,input.begin()+y*width+37);
    }
    EXPECT_EQ(std::memcmp(viewport.data(),referenceViewport.data(),viewport.size()*sizeof(LinearRgb)),0);
    const auto cropped=run(croppedInput,17,13,settings);
    EXPECT_GT(std::abs(cropped.pixels.front().red-viewport.front().red),.01);
    int delivered=0;
    const auto cancelled=sharpenRows(width,height,settings,
        [&](int y,LinearRgb* row,std::size_t n){std::copy_n(input.data()+y*width,n,row);},
        [&](int,const LinearRgb*,const LinearRgb*,std::size_t){++delivered;},[&]{return delivered==3;});
    EXPECT_FALSE(cancelled.complete);
    EXPECT_EQ(cancelled.rowsWritten,3);
    EXPECT_LT(cancelled.rowsRead,height);
    const auto restarted=run(input,width,height,settings);
    EXPECT_EQ(std::memcmp(full.pixels.data(),restarted.pixels.data(),input.size()*sizeof(LinearRgb)),0);
}

TEST(SharpeningQualification, ProductionPolicyMatchesIndependentReferenceAndCancels)
{
    constexpr int width=13, height=9;
    std::vector<LinearRgb> input(width*height), actual(input.size());
    for(std::size_t i=0;i<input.size();++i)
        input[i]={float(i%29)*.07f-.2f,float(i%7)*.2f,float(i%6)*.4f-1.f};
    const auto expected=sharpeningReference(input,width,height,{175,30,7,SharpenHalo::SoftFivePercent});
    int written=0;
    const auto reader=[&](int y,LinearRgb* row,std::size_t count){std::copy_n(input.data()+std::size_t(y)*width,count,row);};
    const auto sink=[&](int y,const LinearRgb*,const LinearRgb* row,std::size_t count){++written;std::copy_n(row,count,actual.data()+std::size_t(y)*width);};
    EXPECT_TRUE(afterimage::imaging::sharpenCompositionRows(width,height,afterimage::Sharpening(175,30,7),reader,sink,[]{return false;}));
    EXPECT_EQ(written,height);
    agreement(actual,expected);
    written=0;
    EXPECT_FALSE(afterimage::imaging::sharpenCompositionRows(width,height,afterimage::Sharpening(175,30,7),reader,sink,[&]{return written>=3;}));
    EXPECT_EQ(written,3);
    written=0;
    EXPECT_TRUE(afterimage::imaging::sharpenCompositionRows(width,height,afterimage::Sharpening(0,30,20),reader,sink,[]{return false;}));
    EXPECT_EQ(std::memcmp(input.data(),actual.data(),input.size()*sizeof(LinearRgb)),0);
}
