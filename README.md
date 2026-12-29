# K-Bench

A Windows tool for testing ECUs over CAN, CAN FD and Ethernet. It works with Vector devices and does not need a CANoe license.

- Monitor and send CAN / CAN FD messages, decode signals with a DBC file
- Send UDS requests over CAN or DoIP and see what the response means: positive or negative, reason, trouble codes, VIN
- Run CAPL scripts and test cases (`.can`)
- Flash ECUs with HEX, S19 or BIN files
- Test the bootloader: run flash sequences from CAPL test cases and inject errors such as a wrong CRC, key or block counter
- Save HTML reports, CAN logs (`.asc`) and Ethernet logs (`.pcap`) automatically

## Try it without hardware

1. Start `build\KBench.exe`.
2. Open the configuration `examples\demo.bbcfg`.
3. Go to the **CAPL** page and click **Run**.

This configuration uses the simulated ECU built into the tool.

## Use it with a Vector device

Download and install two free packages from Vector:

1. [Vector Driver Package](https://www.vector.com/latest-driver-setup-windows): the device driver.
2. [XL Driver Library](https://www.vector.com/en/business-unit/testing-validation-diagnostics/products/network-interfaces/xl-driver-library/): the library K-Bench uses to talk to the driver.

Then connect the device, open K-Bench, go to **Setup**, select the channel and bitrate, and click **Start**. The first time, turn on **Listen only** (the `...` button of the channel) to check the bitrate before sending on a real bus.

## Reports and logs

The files of each CAPL or flash run are saved in the `reports` folder next to the script. The demo saves them in `examples/reports`. To save them somewhere else, use **Setup > Log folder**. Click **Open logs** to open the folder.

## Command line

    kbench-cli run testcases/test.can --config ecu.bbcfg
    kbench-cli flash flash/app.flash --config ecu.bbcfg
    kbench-cli uds "22 F1 90" --config ecu.bbcfg

Run `kbench-cli` without arguments to list all commands. Exit codes: 0 passed, 1 failed, 2 error.

## Folders

| Folder | Content |
|---|---|
| `examples` | Configurations (`.bbcfg`) of a complete demo project |
| `examples/testcases` | CAPL test cases (`.can`) and their helper functions (`.cin`) |
| `examples/simulation` | CAPL scripts that simulate a node, without test cases |
| `examples/flash` | Flash sequences (`.flash`), firmware files in `firmware` |
| `examples/database` | CAN databases (`.dbc`) and diagnostic services (`.diag`) |
| `examples/reports` | Reports and logs of the demo runs, not part of the repository |
| `build` | The programs `KBench.exe` and `kbench-cli.exe` |
| `docs` | Guides |
| `src`, `tests`, `third_party` | Source code of K-Bench, its own tests and libraries |

For your own project, copy `examples` and replace the files.

## Build

Requires Visual Studio with "Desktop development with C++".

    build.bat          build
    build.bat test     build and run the tests

## More documentation

The guides are in Vietnamese.

- [Flash](docs/flash.md): how to write a `.flash` sequence file
- [CAPL](docs/capl.md): what is supported and how it differs from CANoe
- [Reports and logs](docs/report.md): contents and limits of each file type

### Screenshots

All pictures show the demo configuration with the simulated ECU.

**Setup**: channels, diagnostics, files and log folder

![Setup page](docs/images/setup.png)

**Trace**: bus traffic with decoded signals

![Trace page](docs/images/trace.png)

**Diagnostics**: UDS requests and responses

![Diagnostics page](docs/images/diagnostics.png)

**Flash**: progress and result of each step

![Flash page](docs/images/flash.png)

**CAPL**: test cases and their results

![CAPL page](docs/images/capl.png)

## Limitations

Ethernet goes through the Windows network adapter. The tool only sees its own traffic and cannot send or capture raw Ethernet frames yet.
