// PID 1 for a single game. No stock update service or NAND mounts.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/klog.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sound/asound.h>

// Speaker enable is PA1 on Model S. The vendor DT has gpio_shdn=0,
// so the codec driver alone does not bring the external amplifier up.
static void audio_route(int setup)
{
    int fd=open("/dev/mem",O_RDWR|O_SYNC);
    if(fd<0) { perror("audio gpio"); return; }
    volatile uint32_t *ccu=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0x01c20000);
    volatile uint32_t *codec=mmap(NULL,4096,PROT_READ,MAP_SHARED,fd,0x01c23000);
    close(fd);
    if(ccu!=MAP_FAILED) {
        if(setup) {
            ccu[0x810/4] |= 2u;
            ccu[0x800/4] = (ccu[0x800/4] & ~0xf0u) | 0x10u;
        }
        printf("PA1 func=%lu level=%lu\n",(unsigned long)((ccu[0x800/4]>>4)&15),
               (unsigned long)((ccu[0x810/4]>>1)&1));
        munmap((void*)ccu,4096);
    }
    if(codec!=MAP_FAILED) {
        printf("DAC ctl=%08lx mix=%08lx samples=%lu\n",(unsigned long)codec[0xc00/4],
               (unsigned long)codec[0xc20/4],(unsigned long)codec[0xc40/4]);
        munmap((void*)codec,4096);
    }
}

static void mixer_init(void)
{
    int fd=open("/dev/snd/controlC0",O_RDWR);
    if(fd<0) { perror("mixer"); return; }
    struct snd_ctl_elem_id ids[128];
    struct snd_ctl_elem_list list={.space=128,.pids=ids};
    if(ioctl(fd,SNDRV_CTL_IOCTL_ELEM_LIST,&list)<0) perror("mixer list");
    for(unsigned i=0;i<list.used;i++) {
        const char *name=(char*)ids[i].name;
        struct snd_ctl_elem_info info={.id=ids[i]};
        struct snd_ctl_elem_value v={.id=ids[i]};
        if(ioctl(fd,SNDRV_CTL_IOCTL_ELEM_INFO,&info)<0 ||
           (info.type!=SNDRV_CTL_ELEM_TYPE_INTEGER && info.type!=SNDRV_CTL_ELEM_TYPE_BOOLEAN) ||
           ioctl(fd,SNDRV_CTL_IOCTL_ELEM_READ,&v)<0) continue;
        if(!strstr(name,"dac:") && !strstr(name,"head phone") && !strstr(name,"Playback Volume")) continue;
        printf("ctl %s = %ld\n",name,v.value.integer.value[0]);
        if(strcmp(name,"head phone volume") && strcmp(name,"Headphone Playback Volume")) continue;
        long min=info.value.integer.min, max=info.value.integer.max;
        if(info.count>128 || max<=min) continue;
        for(unsigned j=0;j<info.count;j++) v.value.integer.value[j]=min+(max-min)*70/100;
        if(ioctl(fd,SNDRV_CTL_IOCTL_ELEM_WRITE,&v)<0) perror("volume");
        else printf("volume %ld/%ld\n",v.value.integer.value[0],max);
    }
    close(fd);
}

static void save_log(void)
{
    char log[65536];
    int n = klogctl(3,log,sizeof(log));
    if (n>0) {
        int fd=open("/RGApps/kernel.log",O_CREAT|O_WRONLY|O_TRUNC,0644);
        if(fd>=0) { write(fd,log,n); close(fd); }
    }
    sync();
}

static void fs(const char *src,const char *dst,const char *type,unsigned long flags)
{
    mkdir(dst,0755);
    if(mount(src,dst,type,flags,NULL) && errno!=EBUSY) perror(dst);
}

int main(void)
{
    if (getpid()!=1) return 1;
    char game[1025]={0};
    FILE *f=fopen("/RGApps/launch.txt","rb");
    if(f) { fread(game,1,sizeof(game)-1,f); fclose(f); }
    int easy=!strncasecmp(game,"/Roms/easyrpg/",14);
    int handoff=open("/RGApps/handoff.log",O_WRONLY|O_APPEND);
    if(handoff>=0) { dprintf(handoff,"init %s\n",game); fsync(handoff); close(handoff); }
    int log=open(easy?"/RGApps/easy.log":"/RGApps/psx.log",O_CREAT|O_TRUNC|O_WRONLY|O_DSYNC,0644);
    if(log>=0) { dup2(log,1); dup2(log,2); }
    setbuf(stdout,NULL);
    puts("Retro-Go Linux init");
    fs("proc","/proc","proc",0);
    fs("sysfs","/sys","sysfs",0);
    fs("devtmpfs","/dev","devtmpfs",0);
    fs("tmpfs","/tmp","tmpfs",0);
    fs("tmpfs","/mnt","tmpfs",0);
    fs("/","/mnt/SDCARD",NULL,MS_BIND);
    fs("/RGApps/stock","/lib",NULL,MS_BIND);
    fs("/RGApps/stock","/usr/lib",NULL,MS_BIND);
    fs("tmpfs","/dev/shm","tmpfs",0);
    int fd=open("/dev/null",O_RDONLY);
    if(fd>=0) dup2(fd,0);
    fd=open("/RGApps/gpio_keys_polled.ko",O_RDONLY);
    if(fd<0 || syscall(SYS_finit_module,fd,"",0)<0) perror("keys");
    if(fd>=0) close(fd);
    for(int i=0;i<40 && (access("/dev/input/event0",F_OK)||access("/dev/fb0",F_OK));++i) usleep(50000);
    printf("fb %d keys %d dsp %d\n",access("/dev/fb0",F_OK),access("/dev/input/event0",F_OK),access("/dev/dsp",F_OK));
    mixer_init();
    audio_route(1);
    save_log();
    if(!strncasecmp(game,"/Roms/",6) && !strstr(game,"/../") && !access(game,F_OK)) {

        printf("launch %s\n",game);
        pid_t child=fork();
        if(child==0) {
            setenv("PATH","/bin:/usr/bin",1);
            setenv("HOME",easy?"/RGApps/easy":"/RGApps/psx",1);
            setenv("SDL_NOMOUSE","1",1);
            setenv("SDL_AUDIODRIVER","dsp",1);
            if(chdir(getenv("HOME"))) _exit(126);
            if(easy) {
                setenv("RPG_RTP_PATH","/Roms/easyrpg/rtp",1);
                execl("/RGApps/ld-linux.so.3","ld-linux.so.3","--library-path","/RGApps/lib",
                      "/RGApps/easyrpg-player","--fullscreen","--project-path",game,
                      "--rtp-path","/Roms/easyrpg/rtp",(char*)NULL);
            } else {
                execl("/RGApps/psx/pcsx","pcsx","-cdfile",game,(char*)NULL);
            }
            perror("exec");
            _exit(127);
        }
        int status=0;
        if(child>0) {
            for (int tick=0;tick<8;tick++) {
                sleep(1);
                if(waitpid(child,&status,WNOHANG)==child) { child=0; break; }
                if(tick==1 || tick==5) {
                    audio_route(0);
                    char path[64],buf[512];
                    snprintf(path,sizeof(path),"/proc/%d/status",child);
                    FILE *statusfile=fopen(path,"r");
                    if(statusfile) {
                        while(fgets(buf,sizeof(buf),statusfile))
                            if(!strncmp(buf,"State:",6)||!strncmp(buf,"VmRSS:",6)||!strncmp(buf,"Threads:",8)) fputs(buf,stdout);
                        fclose(statusfile);
                    }
                    save_log();
                }
            }
            if(child>0) while(waitpid(child,&status,0)<0 && errno==EINTR) {}
            printf("exit status %d\n",status);
        }
    } else perror("selection");
    save_log();
    mount(NULL,"/",NULL,MS_REMOUNT|MS_RDONLY,NULL);
    reboot(RB_AUTOBOOT);
    for(;;) pause();
}
