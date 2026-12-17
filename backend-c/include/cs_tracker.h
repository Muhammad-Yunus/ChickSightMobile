#ifndef CS_TRACKER_H
#define CS_TRACKER_H

#include "cs_common.h"
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CS_COORD_CENTER = 0,
    CS_COORD_TOPLEFT = 1
} cs_coord_format_t;

typedef enum {
    CS_ORIENT_HORIZONTAL = 0,
    CS_ORIENT_VERTICAL = 1
} cs_line_orientation_t;

typedef enum {
    CS_DIR_TOP_TO_BOTTOM = 0,
    CS_DIR_BOTTOM_TO_TOP = 1,
    CS_DIR_LEFT_TO_RIGHT = 2,
    CS_DIR_RIGHT_TO_LEFT = 3
} cs_line_direction_t;

typedef struct {
    double x;
    double y;
    double w;
    double h;
    double conf;
    int class_id;
    char label[33];
    bool has_track_id;
    char track_id[64];
    bool past_line;
} cs_detected_box_t;

typedef struct {
    double x1;
    double y1;
    double x2;
    double y2;
} cs_counting_line_t;

typedef struct {
    cs_detected_box_t boxes[CS_MAX_BOXES];
    int boxes_count;
    cs_counting_line_t lines[CS_MAX_LINES];
    int lines_count;
    int node_counts[CS_MAX_NODE_COUNTS];
    int node_counts_len;
    int total_count;
    int in_zone_count;
    int crossed_delta;
    double avg_confidence;
    double inference_ms;
    double fps;
    char *image_base64; /* heap allocated optional JPEG/data URI; caller frees */
    bool missing_image;
    int frame_width;
    int frame_height;
    char timestamp[40];
} cs_parsed_frame_t;

cs_coord_format_t cs_parse_coord_format(const char *wire);
const char *cs_coord_format_wire(cs_coord_format_t fmt);

cs_line_orientation_t cs_parse_orientation(const char *wire);
const char *cs_orientation_wire(cs_line_orientation_t orient);

cs_line_direction_t cs_parse_direction(const char *wire, cs_line_orientation_t fallback_orient);
const char *cs_direction_wire(cs_line_direction_t dir);
cs_line_orientation_t cs_orientation_for_direction(cs_line_direction_t dir);

cs_counting_line_t cs_config_to_counting_line(double line_pos, cs_line_direction_t dir);

double cs_signed_side_of_line(double px, double py, const cs_counting_line_t *line);
double cs_signed_perp_distance(double px, double py, const cs_counting_line_t *line,
                               cs_line_direction_t dir);
bool cs_did_track_cross_line(double prev_x, double prev_y, double curr_x, double curr_y,
                             const cs_counting_line_t *line, cs_line_direction_t dir);

bool cs_parse_detection_json(const cJSON *root, double confidence_threshold,
                             cs_coord_format_t coord_format,
                             cs_parsed_frame_t *out_frame);

void cs_finalize_native_boxes(cs_parsed_frame_t *frame, const cs_counting_line_t *line);

cJSON *cs_parsed_frame_to_json(const cs_parsed_frame_t *frame, bool include_image);
void cs_free_parsed_frame(cs_parsed_frame_t *frame);

#ifdef __cplusplus
}
#endif

#endif /* CS_TRACKER_H */
