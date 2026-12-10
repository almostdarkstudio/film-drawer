// Test harness only (build-web.ps1): give the Node build the shell's FILMLUT_* settings, as the .exe gets them.
Module['preRun'] = [function () { for (var k in process.env) if (k.indexOf('FILMLUT_') === 0) ENV[k] = process.env[k]; }];
