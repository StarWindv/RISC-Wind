#ifndef BOOT_H
#define BOOT_H

#include <stdlib.h>
#include <stdbool.h>


struct Booter;
typedef struct Booter Booter_t;


struct BooterLoader {  // 不是 BootLoader, 它是负责拉起 Booter 的, 相当于真机的硅片
    bool     is_inited   ;
    char*    config_path ;
};


/*
[ 复位后指向地址 ] [ 分配内存量 ] [  ]



*/


static inline void load_config(BooterLoader* bl) {
    FILE *fp = open(bl->config_path, "r");
    if (fp == NULL) {
        perror("[BooterLoader] ");
        return 1;
    }

}


#endif // !BOOT_H

