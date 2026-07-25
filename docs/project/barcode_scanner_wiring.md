# E10Y 扫码器接线图

## 引脚分配

当前固件在 `src/bsp/src/bsp_init.cpp` 中使用以下默认接线。

| ESP32-S3 信号 | ESP32-S3 GPIO | E10Y 12-PIN | E10Y 信号 | 方向 |
|--------------| ---:           | ---:       | ---:      | --- |
|      3V3     |   -            | PIN2       | VIN       | ESP32 -> E10Y |
|      GND     | -              | PIN3       | GND       | 共地 |
|   UART1 TXD  |      GPIO17    | PIN4       | RXD       | ESP32 -> E10Y |
|   UART1 RXD  |      GPIO18    | PIN5       | TXD       | E10Y -> ESP32 |    
|    Trigger   |      GPIO14    | PIN12      | nTRIG     | ESP32 -> E10Y |  

UART 参数使用 E10Y 默认值：`9600 bps, 8 data bits, no parity, 1 stop bit`。

## 接线图

```mermaid
flowchart LR
    subgraph ESP["ESP32-S3 最小系统板"]
        ESP_3V3["3V3"]
        ESP_GND["GND"]
        ESP_TX["GPIO17 / UART1 TXD"]
        ESP_RX["GPIO18 / UART1 RXD"]
        ESP_TRIG["GPIO14 / nTRIG 控制"]
    end

    subgraph E10Y["E10Y 条码识读引擎 12-PIN FPC"]
        E10Y_VIN["PIN2 VIN"]
        E10Y_GND["PIN3 GND"]
        E10Y_RX["PIN4 RXD"]
        E10Y_TX["PIN5 TXD"]
        E10Y_TRIG["PIN12 nTRIG"]
    end

    ESP_3V3 -->|"3.3V 电源"| E10Y_VIN
    ESP_GND ---|"共地"| E10Y_GND
    ESP_TX -->|"串口发送"| E10Y_RX
    E10Y_TX -->|"扫码结果/指令响应"| ESP_RX
    ESP_TRIG -->|"低电平触发，开漏输出"| E10Y_TRIG
```

## 连接注意

- E10Y 是 3.3V TTL 电平，VIN 和 IO 不要接 5V。
- 串口需要交叉连接：ESP32 `TXD` 接 E10Y `RXD`，ESP32 `RXD` 接 E10Y `TXD`。
- `nTRIG` 为低电平有效，E10Y 内部弱上拉；固件默认把 GPIO14 配成开漏输出。
- 如果暂时不接 `nTRIG`，驱动会尝试使用指令模式开始/停止识读，但推荐按上表接好硬件触发脚。
- E10Y PIN1、PIN11 悬空；PIN6/PIN7 USB、PIN9 Buz、PIN10 LED 当前固件未使用。
