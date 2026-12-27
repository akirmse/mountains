/*
 * MIT License
 * 
 * Copyright (c) 2017 Andrew Kirmse
 * 
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * 
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

// Filters a text file of lat, lngs by a polygon specified in a KML file.

#include "easylogging++.h"
#include "filter.h"
#include "getopt_internal.h"
#include "latlng.h"
#include "util.h"

#include <fstream>
#include <string>
#include <vector>

using std::string;
using std::vector;

INITIALIZE_EASYLOGGINGPP

static void usage() {
  printf("Usage:\n");
  printf("  filter_points input_file polygon_file output_file\n");
  printf("  Filters input_file, printing only lines inside the polygon in polygon_file to output_file\n");
  printf("\n");
  printf("  Options:\n");
  printf("  -a longitude    Add 360 to any longitudes < this value in polygon.\n");
  printf("                  Allows polygon to cross antimeridian (negative longitude gets +360)\n");
  printf("  -x              Print only lines *outside* the polygon instead\n");
  printf("\n");
  exit(1);
}

int main(int argc, char **argv) {
  double wrapLongitude = -180;
  bool includeInside = true;
  
  // Parse options
  START_EASYLOGGINGPP(argc, argv);
  int ch;
  string str;
  // Swallow --v that's parsed by the easylogging library
  const struct option long_options[] = {
    {"v", required_argument, nullptr, 0},
    {nullptr, 0, 0, 0},
  };
  while ((ch = getopt_long(argc, argv, "a:x", long_options, nullptr)) != -1) {
    switch (ch) {
    case 'a':
      wrapLongitude = atof(optarg);
      break;
    case 'x':
      includeInside = false;
      break;
    }
  }
  argc -= optind;
  argv += optind;

  if (argc < 3) {
    usage();
  }

  string inputFilename = argv[0];
  string polygonFilename = argv[1];
  string outputFilename = argv[2];

  // Read polygon
  Filter filter;
  if (!filter.addPolygonsFromKml(polygonFilename)) {
    exit(1);
  }

  // Wrap around antimeridian?
  filter.setWrapLongitude(wrapLongitude);
  
  if (!fileExists(inputFilename)) {
    printf("Can't find input file %s\n", inputFilename.c_str());
    exit(1);
  }

  std::ifstream inputFile(inputFilename);
  if (!inputFile.is_open()) {
    printf("Can't open input file %s\n", inputFilename.c_str());
    exit(1);
  }
  std::ofstream outputFile(outputFilename);
  
  string line;
  vector<string> elements;
  int numPointsInPolygon = 0;
  int numPointsNotInPolygon = 0;
  while (inputFile.good()) {
    std::getline(inputFile, line);

    // Skip blank lines and comments
    if (line.empty() || line[0] == '#') {
      continue;
    }

    split(line, ',', elements);
    double lat = stod(elements[0]);
    double lng = stod(elements[1]);
    LatLng point(lat, lng);

    bool isInside = filter.isPointInside(point);
    if (isInside) {
      VLOG(1) << "Point is in polygon: " <<  lat << ", " <<  lng;
      numPointsInPolygon += 1;
    } else {
      VLOG(1) << "Point is not in polygon: " <<  lat << ", " <<  lng;
      numPointsNotInPolygon += 1;
    }
    
    if ((isInside && includeInside) || (!isInside && !includeInside)) {
      outputFile << line << std::endl;
    }
  }

  outputFile.close();
  if (!outputFile) {
    printf("Couldn't write output file %s\n", outputFilename.c_str());
    exit(1);
  }
  printf("Found %d points in polygon, %d points outside\n",
         numPointsInPolygon, numPointsNotInPolygon);
}
