#!/usr/bin/env python3
"""SPI NOR driver against the controller/flash model, for the two boards with a 2 MiB chip: the Action (5e4015) and the Vision 211646 (5e4015 or 856015)."""
from pathlib import Path
import subprocess,tempfile
sdk=Path(__file__).resolve().parents[1]
for board in ('action-vision','vision-211646'):
  with tempfile.TemporaryDirectory(prefix='jt5295-spi-') as directory:
      binary=Path(directory)/'model'
      subprocess.run(['cc','-std=c11','-O2','-no-pie','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                      '-I'+str(sdk/'tests/mock'),'-I'+str(sdk/'include'),'-I'+str(sdk/'boards'/board),
                      str(sdk/'src/spi.c'),str(sdk/'tests/spi_model.c'),'-o',str(binary)],check=True)
      subprocess.run([str(binary)],check=True)
