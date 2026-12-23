#pragma once
struct Rhythm {
    bool drums=false;
    int mask[3]={0x0101,0x1010,0x5555};
    float level=.65f;
    Buf sounds[3];
    double hz[3]{};
    Rhythm(){
        Random noise(1234);
        for(int d=0;d<3;++d){
            hz[d]=48000;
            sounds[d].setSize(1,14400);
            float prev=0;
            for(int i=0;i<14400;++i){
                double t=i/48000., x=noise.nextFloat()*2-1;
                double v=d==0?sin(6.283185*(51*t+1.6*(1-exp(-80*t))))*exp(-19*t):
                    d==1?(.64*x+.36*sin(1180*t))*exp(-27*t):.26*(x-prev)*exp(-65*t);
                sounds[d].setSample(0,i,float(v*std::min(1.,t*2000)*(1-t/.3)));
                prev=float(x);
            }
        }
    }
    float tick(double beats,double seconds) const {
        float sum=0;
        int now=int(std::floor(beats*4));
        for(int d=0;d<3;++d){
            for(int back=0;back<16;++back){
                int step=now-back;
                if(!(mask[d]&(1<<(step&15))))continue;
                double at=(beats-step*.25)*seconds*hz[d];
                if(at>=0 && at<sounds[d].getNumSamples()-1){
                    int k=int(at);
                    auto p=sounds[d].getReadPointer(0);
                    sum+=p[k]+float(at-k)*(p[k+1]-p[k]);
                }
                break;
            }
        }
        return sum*.46f*level;
    }
};
