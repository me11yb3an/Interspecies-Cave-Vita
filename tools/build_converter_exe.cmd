@echo off
setlocal
set "CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if not exist "%CSC%" set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
  echo ERROR: the .NET Framework C# compiler was not found.
  exit /b 1
)
if not exist "%~dp0..\dist" mkdir "%~dp0..\dist"
python "%~dp0make_converter_bundle.py"
if errorlevel 1 exit /b 1
"%CSC%" /nologo /target:winexe /optimize+ /out:"%~dp0..\dist\Interspecies Cave Converter.exe" /win32icon:"%~dp0converter_gui\udonge.ico" /reference:System.Windows.Forms.dll /reference:System.Drawing.dll /reference:System.IO.Compression.dll /reference:System.IO.Compression.FileSystem.dll /resource:"%~dp0converter_bundle.zip",UdongeConverter.ConverterBundle.zip "%~dp0converter_gui\Program.cs"
if errorlevel 1 exit /b 1
echo Built "%~dp0..\dist\Interspecies Cave Converter.exe"
