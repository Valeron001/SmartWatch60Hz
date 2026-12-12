/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#include "ble_tt_counter.h"
#include "ble_api.h"
#include "qmi8658_wrapper.h"
#include "imu_service.h"

#include <math.h>
extern bool win_lost;
extern bool tt_counter_was_active;
extern bool tt_counter_was_pause;
extern bool tt_counter_was_resume;
/* ============================================================
 *  I2C init � QMI8658 uses existing BSP I2C bus
 * ============================================================ */
void start_i2c(void) {
    /* BSP I2C already initialized in main.cpp via bsp_i2c_init() */
    /* QMI8658 initialized separately in qmi8658_wrapper_init() */
    ESP_LOGI("MPU", "I2C BSP bus ready, QMI8658 init deferred to app_init");
}

/* ============================================================
 *  MPU data acquisition + angle/accel event bits
 * ============================================================ */
void taskDataMPUpitch (void *arg){
    int16_t angleX;
    int16_t angleXlast=0;
    int16_t angleY;
    int16_t angleYlast=0;
    int16_t angleZ;
    int16_t angleZlast=0;
    EventBits_t uxBits;

    /* Zone state machine with consecutive-sample confirmation.
     * A zone change is committed only when the target zone persists for
     * ZONE_CONFIRM_SAMPLES consecutive valid (non-UNKNOWN) measurements.
     * UNKNOWN samples (e.g. during post-impact holdoff) do not reset progress,
     * so rapid P90/P_C/P_90 transitions during rallies remain possible.
     */
    typedef enum { ZONE_P90, ZONE_P_C, ZONE_P_90, ZONE_UNKNOWN } pitch_zone_t;
    pitch_zone_t current_zone = ZONE_UNKNOWN;



    /* Consecutive confirmation counters.  P90 is the hardest transition to
     * detect during a fast wrist raise, so it gets a shorter confirmation
     * count than P_C / P_90.
     */
    int confirm_p90 = 0, confirm_pc = 0, confirm_pm90 = 0;
    const int CONFIRM_P90 = 2;     /* 20 ms at 100 Hz */
    const int CONFIRM_PC  = 2;     /* 20 ms */
    const int CONFIRM_PM90 = 2;    /* 20 ms */

    int rejected_by_majority = 0;
    int accepted_changes = 0;
    int diag_print_count = 0;

    
    for(;;){
        if(tt_counter_was_pause){
            if (xHandleA_MAXfalse)        { vTaskSuspend(xHandleA_MAXfalse);         }        
            if (xHandleDataSetOverB)      { vTaskSuspend(xHandleDataSetOverB);       }
            if (xHandleDataSetOut)        { vTaskSuspend(xHandleDataSetOut);         }
            if (xHandleDataSetOverA)      { vTaskSuspend(xHandleDataSetOverA);       }
            if (xHandleDataVictory)       { vTaskSuspend(xHandleDataVictory);        }
            if (xHandleDataStartSet)      { vTaskSuspend(xHandleDataStartSet);       }
            if (xHandleDataSetInProgress) { vTaskSuspend(xHandleDataSetInProgress);  }
            if (xHandleDataTlow)          { vTaskSuspend(xHandleDataTlow);           }
            ESP_LOGI("MPU", "8 task MPU suspended ");
            tt_counter_was_pause=false;
            //vTaskDelete(NULL);
            
        }
        if(tt_counter_was_resume){
            //if (xHandleMPU)            { vTaskResume(xHandleMPU); }
            //if (xHandleTaskButton)     { vTaskResume(xHandleTaskButton); }
            //if (xHandleDataPLAYERWON)  { vTaskResume(xHandleDataPLAYERWON); }
            if (xHandleDataSetOverA)   { vTaskResume(xHandleDataSetOverA); }
            if (xHandleDataSetOverB)   { vTaskResume(xHandleDataSetOverB); }
            
            //if (xHandleDataAccel)      { vTaskResume(xHandleDataAccel); }
            //if (xHandleDataCancel)     { vTaskResume(xHandleDataCancel); }
            if (xHandleDataStartSet)   { vTaskResume(xHandleDataStartSet); }
            //if (xHandleDataLost)       { vTaskResume(xHandleDataLost); }
            if (xHandleDataSetInProgress) { vTaskResume(xHandleDataSetInProgress); }
            if (xHandleDataSetOut)     { vTaskResume(xHandleDataSetOut); }
            if (xHandleDataVictory)    { vTaskResume(xHandleDataVictory); }
            if (xHandleA_MAXfalse)     { vTaskResume(xHandleA_MAXfalse); }
            if (xHandleDataTlow)      { vTaskResume(xHandleDataTlow); }
            tt_counter_was_resume=false;
            ESP_LOGI("MPU", "8 task MPU resumed ");
        }
        if(!tt_counter_was_active){
            if (xHandleA_MAXfalse)        { vTaskDelete(xHandleA_MAXfalse);        xHandleA_MAXfalse = NULL;  } 
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataSetOverB)      { vTaskDelete(xHandleDataSetOverB);      xHandleDataSetOverB = NULL; }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataSetOut)        { vTaskDelete(xHandleDataSetOut);        xHandleDataSetOut = NULL;  }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataSetOverA)      { vTaskDelete(xHandleDataSetOverA);      xHandleDataSetOverA = NULL; }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataVictory)       { vTaskDelete(xHandleDataVictory);       xHandleDataVictory = NULL; }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataStartSet)      { vTaskDelete(xHandleDataStartSet);      xHandleDataStartSet = NULL; }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataSetInProgress) { vTaskDelete(xHandleDataSetInProgress); xHandleDataSetInProgress = NULL; }
            vTaskDelay(pdMS_TO_TICKS(1));
            if (xHandleDataTlow) { vTaskDelete(xHandleDataTlow); xHandleDataTlow = NULL; }
            ESP_LOGI("MPU", " 8 tasks MPU  and taskDataMPUpitch deleted ");
            vTaskDelete(NULL);
        }

        /* Read latest IMU data from shared service */
        {
            float yaw_rad = 0.0f, pitch_rad = 0.0f, roll_rad = 0.0f;
            int16_t accel_real = 0;
            float ax_g = 0.0f, ay_g = 0.0f, az_g = 0.0f;
            if (imu_service_get_ypr_rad(&yaw_rad, &pitch_rad, &roll_rad)) {
                ypr[0] = yaw_rad;
                ypr[1] = pitch_rad;
                ypr[2] = roll_rad;
            }
            if (imu_service_get_accel_real(&accel_real)) {
                accelReal_ = accel_real;
            }
            imu_service_get_accel_g(&ax_g, &ay_g, &az_g);
            (void)ax_g; (void)ay_g; (void)az_g;
        }

        if (CONN_FLAG && MPUTAG && imu_service_is_calibrated()){
            /*if ((++log_counter % 10) == 0) {
                ESP_LOGI("IMU","IMU fused: pitch=%.2f roll=%.2f yaw=%.2f accelReal=%d\n",
                       ypr[1] * 180.0f / M_PI, ypr[2] * 180.0f / M_PI,
                       ypr[0] * 180.0f / M_PI, accelReal_);
            }*/
            /* During an impact the accelerometer is dominated by motion
             * acceleration, so the tilt angle from the IMU service can
             * momentarily jump into the wrong zone.  Do not update the
             * orientation zone bits while A_MAX is active or shortly after;
             * A_MAX itself is still handled below for the win/loss impact logic.
             */
            static int post_impact_holdoff = 0;
            if (accelReal_ > accelMax) {
                post_impact_holdoff = 12; /* 12 * 10 ms = 120 ms holdoff after impact */
            } else if (post_impact_holdoff > 0) {
                post_impact_holdoff--;
            }
            bool impact_active = (accelReal_ > accelMax) || (post_impact_holdoff > 0);

            /* Classify current sample into a pitch zone without touching event bits.
             * Normalize pitch to [-180, 180] first so wrap-around does not break zones.
             * Hysteresis: thresholds depend on the currently committed zone so that
             * small oscillations on a boundary do not flip the zone back and forth.
             */
            pitch_zone_t measured_zone = ZONE_UNKNOWN;
            float pitch_deg = ypr[1] * 180.0f / M_PI;
            while (pitch_deg > 180.0f) pitch_deg -= 360.0f;
            while (pitch_deg < -180.0f) pitch_deg += 360.0f;
            if (!impact_active) {
                /* Hysteresis margin: zone must move this far past the nominal boundary
                 * before the committed zone changes.  Reduced to let the wrist pass
                 * quickly through P_C after a P90 hit, so setoverA does not fire before
                 * P_90 is reached.
                 */
                const float hyst = 3.0f;
                const float hyst_exit_p90 = 6.0f;
                const float p90_entry_offset = 4.0f;

                /* Helper thresholds from the original non-hysteretic logic. */
                float p90_low  = mainAngleUp - angle_90offset;
                float p90_high = 180.0f - mainAngleUp + angle_90offset;
                float p_90_low  = mainAngleDown - angle_90offset;
                float p_90_high = mainAngleDown + angle_90offset;
                float p_c_up    = mainAngleUp - angle_90offset;
                float p_c_down  = mainAngleDown + angle_90offset;
                float p90_entry_low = p90_low - p90_entry_offset;

                if (current_zone == ZONE_P90) {
                    /* Already in +90: leave only when pitch drops below the lower boundary. */
                    if (pitch_deg < (p90_low - hyst_exit_p90)) {
                        measured_zone = ZONE_P_C;
                    } else {
                        measured_zone = ZONE_P90;
                    }
                } else if (current_zone == ZONE_P_90) {
                    /* Already in -90: leave only when pitch rises above the upper boundary. */
                    if (pitch_deg > (p_90_high + hyst)) {
                        measured_zone = ZONE_P_C;
                    } else {
                        measured_zone = ZONE_P_90;
                    }
                } else {
                    /* Currently in P_C (or unknown): use standard thresholds to enter +90/-90. */
                    if (pitch_deg > p90_entry_low && pitch_deg < p90_high) {
                        measured_zone = ZONE_P90;
                    } else if (pitch_deg < p_90_high && pitch_deg > p_90_low) {
                        measured_zone = ZONE_P_90;
                    } else if ((pitch_deg >= p_c_down && pitch_deg <= p_c_up) ||
                               (pitch_deg <= p_90_low && pitch_deg >= -180.0f)) {
                        measured_zone = ZONE_P_C;
                    }
                }
            }

            /* Consecutive confirmation counters.  UNKNOWN samples (during
             * post-impact holdoff) do not change counters, so a brief impact
             * pause does not reset a pending zone transition.
             */
            if (measured_zone != ZONE_UNKNOWN) {
                if (measured_zone == ZONE_P90) {
                    confirm_p90++;
                    confirm_pc = 0;
                    confirm_pm90 = 0;
                } else if (measured_zone == ZONE_P_C) {
                    confirm_pc++;
                    confirm_p90 = 0;
                    confirm_pm90 = 0;
                } else if (measured_zone == ZONE_P_90) {
                    confirm_pm90++;
                    confirm_p90 = 0;
                    confirm_pc = 0;
                }
            }

            /* Determine which zone, if any, has reached its confirmation count. */
            pitch_zone_t confirmed_zone = ZONE_UNKNOWN;
            if (confirm_p90 >= CONFIRM_P90)    confirmed_zone = ZONE_P90;
            else if (confirm_pc >= CONFIRM_PC)  confirmed_zone = ZONE_P_C;
            else if (confirm_pm90 >= CONFIRM_PM90) confirmed_zone = ZONE_P_90;

            /* Commit the confirmed zone if it differs from current. */
            if (confirmed_zone != ZONE_UNKNOWN && confirmed_zone != current_zone) {
                current_zone = confirmed_zone;
                confirm_p90 = confirm_pc = confirm_pm90 = 0;
                accepted_changes++;
                switch (current_zone) {
                    case ZONE_P90:
                        xEventGroupSetBits(xEventGroupMpu, P90);
                        xEventGroupClearBits(xEventGroupMpu, P_C | P_90);
                        printf("measurement_cycle Pitch +90 : %f \n", pitch_deg);
                        if(ble_ota_config.control_ota==4){
                            len = snprintf(status_msg, sizeof(status_msg), "measurement_cycle Pitch +90 : %f", pitch_deg);
                            ble_api_ota_set_info(status_msg,len);
                        }
                        break;
                    case ZONE_P_90:
                        xEventGroupSetBits(xEventGroupMpu, P_90);
                        xEventGroupClearBits(xEventGroupMpu, P_C | P90);
                        xEventGroupClearBits(xEventGroupMpu, A_MAX | A_HIGH);
                        xEventGroupSetBits(xEventGroupMpu, A_LOW);
                        printf("measurement_cycle Pitch -90 : %f \n", pitch_deg);
                        if(ble_ota_config.control_ota==4){
                            len = snprintf(status_msg, sizeof(status_msg), "measurement_cycle Pitch -90 : %f", pitch_deg);
                            ble_api_ota_set_info(status_msg,len);
                        }
                        break;
                    case ZONE_P_C:
                        xEventGroupSetBits(xEventGroupMpu, P_C);
                        xEventGroupClearBits(xEventGroupMpu, P_90 | P90);
                        printf("measurement_cycle Pitch P_C : %f \n", pitch_deg);
                        if(ble_ota_config.control_ota==4){
                            len = snprintf(status_msg, sizeof(status_msg), "measurement_cycle Pitch P_C : %f", pitch_deg);
                            ble_api_ota_set_info(status_msg,len);
                        }
                        break;
                    default:
                        break;
                }
            } else if (measured_zone != ZONE_UNKNOWN &&
                       measured_zone != current_zone &&
                       measured_zone != confirmed_zone) {
                /* A different zone was measured but not yet confirmed. */
                rejected_by_majority++;
            }

            /* Real-time filter diagnostics: every ~500 ms print counts and state. */
            if ((++diag_print_count % 50) == 0) {
                printf("ZONE filt: acc=%d rej=%d cur=%d conf=%d/%d/%d | pitch=%.1f\n",
                       accepted_changes, rejected_by_majority,
                       (int)current_zone, confirm_p90, confirm_pc, confirm_pm90,
                       pitch_deg);
            }

            if (accelReal_ > accelMax) {
                xEventGroupSetBits(xEventGroupMpu, A_MAX);
                printf("accelReal MAX : %d \n", accelReal_);
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "accelReal MAX : %d", accelReal_);
                    ble_api_ota_set_info(status_msg,len);
                }
            } else {
                //uxBits=xEventGroupGetBits(xEventGroupMpu);
                //if((uxBits & P90) ==P90){
                    //printf("A_MAX CLEAR:  T_90=%x T90=%x   P90=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & P90) == P90, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);    
                    xEventGroupClearBits(xEventGroupMpu, A_MAX);
                //}
            }
            if (accelReal_ < accelGameOn) {
                xEventGroupSetBits(xEventGroupMpu, A_LOW);
                xEventGroupClearBits(xEventGroupMpu, A_HIGH);
            } else {
                xEventGroupSetBits(xEventGroupMpu, A_HIGH);
                xEventGroupClearBits(xEventGroupMpu, A_LOW);
                printf("accelReal inside GAME ON!!!!!!!: %d \n", accelReal_);
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "accelReal inside GAME ON!!!!!!!: %d", accelReal_);
                    ble_api_ota_set_info(status_msg,len);
                }
            }
            angleX = ((int16_t)(ypr[1] * 180 / M_PI)); //pitch
            angleY = ((int16_t)(ypr[0] * 180 / M_PI)); //yaw
            angleZ = ((int16_t)(ypr[2] * 180 / M_PI)); //roll
            
            if (abs(angleX - angleXlast) < startAngleOffSet) {
                xEventGroupSetBits(xEventGroupMpu, ANGLEINX);
                xEventGroupClearBits(xEventGroupMpu, ANGLEOUTX);
            } else {
                xEventGroupSetBits(xEventGroupMpu, ANGLEOUTX);
                xEventGroupClearBits(xEventGroupMpu, ANGLEINX);
            }
            if (abs(angleY - angleYlast) < startAngleOffSet) {
                xEventGroupClearBits(xEventGroupMpu, ANGLEOUTY);
            } else {
                xEventGroupSetBits(xEventGroupMpu, ANGLEOUTY);
            }
            if (abs(angleZ - angleZlast) < startAngleOffSet) {
                
                xEventGroupClearBits(xEventGroupMpu, ANGLEOUTZ);
            } else {
                xEventGroupSetBits(xEventGroupMpu, ANGLEOUTZ);
            }
            /* Display backlight hysteresis based on roll (angleZ)
             * OFF -> ON at > -5 deg,  ON -> OFF at < -15 or > 80 deg */
            {
                static bool disp_on = true;
                uxBits=xEventGroupGetBits(xEventGroupMpu);
                if (disp_on) {
                    if ((angleZ < -15 || angleZ > 80) || ((uxBits & P_90) ==P_90) ) {
                        xEventGroupSetBits(xEventGroup, EV_DISPOFF);
                        xEventGroupClearBits(xEventGroup, EV_DISPON);
                        disp_on = false;
                    }
                } else {
                    if ((angleZ > -5 && angleZ < 75) && ((uxBits & P_90) ==0)) {
                        xEventGroupSetBits(xEventGroup, EV_DISPON);
                        xEventGroupClearBits(xEventGroup, EV_DISPOFF);
                        disp_on = true;
                    }
                }
            }
            

            
            angleXlast = angleX;
            angleYlast = angleY;
            angleZlast = angleZ;
        }   
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}

/* ============================================================
 *  A_MAX false filter
 * ============================================================ */
void taskA_MAXfalse(void* arg){
    EventBits_t uxBits;
    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU))
        {
            if (turbo)
            {
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    A_MAX | P90, 
                    pdFALSE,
                    pdTRUE,
                    portMAX_DELAY);
                if ((uxBits & A_MAX) == A_MAX)
                {
                    printf("A_MAXfalse     :  T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & APAUSEON) == APAUSEON, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    if (ble_ota_config.control_ota == 4)
                    {
                        len = snprintf(status_msg, sizeof(status_msg), "A_MAXfalse!______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg, len);
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan*4));
    }        
}

/* ============================================================
 *  accelUp � main player win logic
 * ============================================================ */
void accelUp(uint16_t bit){   
    EventBits_t uxBits; 
    if (CONN_FLAG ){
        /* Reset stale A_MAX from the arm-lowering motion before waiting for the
         * deliberate WON jerk that must come after the vibro cue.
         */
        xEventGroupClearBits(xEventGroupMpu, A_MAX);

        uxBits = xEventGroupWaitBits(
            xEventGroupMpu,
            bit | A_MAX ,
            pdFALSE, //����� ��� pdTRUE
            pdTRUE,  // �������� ���� �����
            pdMS_TO_TICKS(2000));
        if ((uxBits & (A_MAX | bit)) == (A_MAX | bit)  ) {
            uxBits=xEventGroupGetBits(xEventGroupMpu);
            if ((uxBits & (PLAYERWON  | PLAYERLOST)) == 0 ) {
                xEventGroupSetBits(xEventGroupMpu, PLAYERWON);
                vTaskDelay(pdMS_TO_TICKS(700));
                printf("vibro WIN: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "vibro WIN______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x ", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                }
                if (callBackVibro) {
                    xTimerStart(wake_down_disconn_timer, pdFALSE);
                    uint8_t u_b0 = (uint8_t)(accelReal_ / 10000 >> 0);
                    uint8_t u_b1 = (uint8_t)((accelReal_ - (accelReal_ / 10000 >> 0) * 10000) / 1000 >> 0);
                    uint8_t u_b2 = (uint8_t)((accelReal_ - (accelReal_ / 1000 >> 0) * 1000) / 100 >> 0);
                    uint8_t u_b3 = (uint8_t)((accelReal_ - (accelReal_ / 100 >> 0) * 100) / 10 >> 0);
                    uint8_t u_b4 = (uint8_t)((accelReal_ - (accelReal_ / 10 >> 0) * 10) / 1 >> 0);
                    uint8_t aR[5] = {u_b0, u_b1, u_b2, u_b3, u_b4};
                    ble_api_set_char_value(BLE_CHAR_MPU_ACCEL, aR, sizeof(aR));
                    esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU_ACCEL, aR, sizeof(aR));
                    if (ret) {
                        ESP_LOGE("Error ", "set attr Accel UP  to value accel error, error code = %x", ret);
                    }
                }
                printf("ENTER win:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "ENTER WIN_______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                }
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    T90 | PLAYERWON,
                    pdFALSE,
                    pdTRUE,
                    pdMS_TO_TICKS(portMAX_DELAY));
                printf("EXIT win:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "EXIT WIN______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                }
                xEventGroupClearBits(xEventGroupMpu, bit | A_MAX );
                xSemaphoreGive(xSemaphoreWLC); 
            }
        }        
    }   
}

/* ============================================================
 *  taskPLayerWon � win detection
 *
 *  After an A_MAX impact we accept a win if P90 is observed either
 *  350 ms before the impact OR within 350 ms after the impact.
 *  The win is then confirmed by the normal set-over sequence
 *  (P_90 followed by T_90/T_A) before PLAYERWON is raised.
 * ============================================================ */
void taskPLayerWon(void *arg){

    EventBits_t uxBits;
    TickType_t last_p90_tick = 0;
    (void)arg;

    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU))
        {
            /* 1) Poll continuously: track P90 and wait for an impact (A_MAX).
             * last_p90_tick must stay fresh while we are waiting for the hit.
             */
            TickType_t amax_tick = 0;
            bool amax_found = false;
            last_p90_tick = 0;
            for (;;) {
                uxBits = xEventGroupGetBits(xEventGroupMpu);
                TickType_t now = xTaskGetTickCount();
                if ((uxBits & P90) == P90) {
                    last_p90_tick = now;
                }
                if ((uxBits & A_MAX) == A_MAX) {
                    amax_tick = now;
                    amax_found = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (!amax_found) {
                continue;
            }
            printf("1___TASK A-MAX:T_90=%x T90=%x   P90=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x  last_p90=%lu\n",
                   (uxBits & P_90) == P_90, (uxBits & T90) == T90, (uxBits & P90) == P90,
                   (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST,
                   (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX,
                   (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW,
                   (unsigned long)(amax_tick - last_p90_tick));

            /* 2) Look for P90 within 350 ms after A_MAX. */
            bool p90_seen_after = false;
            TickType_t p90_after_tick = 0;
            for (int i = 0; i < 35; ++i) {
                vTaskDelay(pdMS_TO_TICKS(10));
                uxBits = xEventGroupGetBits(xEventGroupMpu);
                TickType_t now = xTaskGetTickCount();
                if ((uxBits & P90) == P90) {
                    p90_seen_after = true;
                    p90_after_tick = now;
                    break;
                }
                if (now - amax_tick >= pdMS_TO_TICKS(350)) {
                    break;
                }
            }

            /* 3) Accept win if P90 was within 350 ms before or after A_MAX. */
            bool p90_seen_before = (last_p90_tick != 0) &&
                                   ((amax_tick - last_p90_tick) < pdMS_TO_TICKS(350));
            if (!p90_seen_before && !p90_seen_after) {
                printf("A-MAX no win: before=%x after=%x last_p90=%lu amax=%lu\n",
                       p90_seen_before, p90_seen_after,
                       (unsigned long)last_p90_tick, (unsigned long)amax_tick);
                continue;
            }
            printf("WIN trigger: before=%x after=%x dt_before=%lu dt_after=%lu\n",
                   p90_seen_before, p90_seen_after,
                   (unsigned long)(amax_tick - last_p90_tick),
                   (unsigned long)(p90_seen_after ? (p90_after_tick - amax_tick) : 9999));

            /* Winning hit confirmed � vibro pulse */
            gpio_set_level(CONFIG_GPIO_OUTPUT_vibro, 1);
            vTaskDelay(200 / portTICK_PERIOD_MS);
            gpio_set_level(CONFIG_GPIO_OUTPUT_vibro, 0);
            printf("TASK A-MAX:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                   (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                   (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                   (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
            if (ble_ota_config.control_ota == 4) {
                len = snprintf(status_msg, sizeof(status_msg), "TASK A-MAX =: %d", accelReal_);
                ble_api_ota_set_info(status_msg, len);
            }

            /* 3) Wait for the wrist to drop to P_90, then confirm T_90/T_A. */
            TickType_t p90_wait_start = xTaskGetTickCount();
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                P_90,
                pdFALSE,
                pdFALSE,
                pdMS_TO_TICKS(2300));
            TickType_t p90_wait_dt = xTaskGetTickCount() - p90_wait_start;
            printf("TASK A-MAX P_90:T_90=%x T90=%x   P_90=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x dt=%lu\n",
                   (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & P_90) == P_90,
                   (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                   (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW,
                   (unsigned long)p90_wait_dt);
            if ((uxBits & P_90) == P_90) {
                if (ble_ota_config.control_ota == 4) {
                    len = snprintf(status_msg, sizeof(status_msg), "TASK A-MAX P_90 =:");
                    ble_api_ota_set_info(status_msg, len);
                }
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    T_90 | T_A,
                    pdFALSE,
                    pdFALSE,
                    pdMS_TO_TICKS(6000));
                printf("2__TASK A-MAX P_90:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                       (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                       (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                       (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if ((uxBits & (PLAYERWON | PLAYERLOST)) == 0 &&
                    (((uxBits & T_90) == T_90) || ((uxBits & T_A) == T_A))) {
                    xEventGroupSetBits(xEventGroupMpu, PLAYERWON);
                    printf("!PlayerWON turbo  :T_A=%x T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                           (uxBits & T_A) == T_A, (uxBits & T_90) == T_90, (uxBits & T90) == T90,
                           (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST,
                           (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    if (ble_ota_config.control_ota == 4) {
                        len = snprintf(status_msg, sizeof(status_msg), "!PlayerWON turbo: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x",
                                       (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                                       (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                                       (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        gatts_set_OTA_attr_value(status_msg, len);
                    }
                    if (callBackVibro) {
                        xTimerStart(wake_down_disconn_timer, pdFALSE);
                        uint8_t u_b0 = (uint8_t)(accelReal_ / 10000 >> 0);
                        uint8_t u_b1 = (uint8_t)((accelReal_ - (accelReal_ / 10000 >> 0) * 10000) / 1000 >> 0);
                        uint8_t u_b2 = (uint8_t)((accelReal_ - (accelReal_ / 1000 >> 0) * 1000) / 100 >> 0);
                        uint8_t u_b3 = (uint8_t)((accelReal_ - (accelReal_ / 100 >> 0) * 100) / 10 >> 0);
                        uint8_t u_b4 = (uint8_t)((accelReal_ - (accelReal_ / 10 >> 0) * 10) / 1 >> 0);
                        uint8_t aR[5] = {u_b0, u_b1, u_b2, u_b3, u_b4};
                        ble_api_set_char_value(BLE_CHAR_MPU_ACCEL, aR, sizeof(aR));
                        esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU_ACCEL, aR, sizeof(aR));
                        if (ret) {
                            ESP_LOGE("Error ", "set attr Player Won to value accel error, error code = %x", ret);
                        }
                        printf("ENTER won turbo_:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                               (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                               (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                               (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        if (ble_ota_config.control_ota == 4) {
                            len = snprintf(status_msg, sizeof(status_msg), "ENTER WON turbo_: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x",
                                           (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                                           (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                                           (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                            gatts_set_OTA_attr_value(status_msg, len);
                        }
                        printf("ENTER won turbo_:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                               (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                               (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                               (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        if (ble_ota_config.control_ota == 4) {
                            len = snprintf(status_msg, sizeof(status_msg), "ENTER WON turbo_: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x",
                                           (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                                           (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                                           (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                            gatts_set_OTA_attr_value(status_msg, len);
                        }
                        /* Block until the set is over (T90) and let setoverA/B
                         * consume the semaphore.  This also clears PLAYERWON so
                         * the next rally starts clean.
                         */
                        uxBits = xEventGroupWaitBits(
                            xEventGroupMpu,
                            T90 | PLAYERWON,
                            pdFALSE,
                            pdTRUE,
                            pdMS_TO_TICKS(portMAX_DELAY));
                        printf("EXIT won turbo_:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",
                               (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                               (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                               (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        if (ble_ota_config.control_ota == 4) {
                            len = snprintf(status_msg, sizeof(status_msg), "EXIT WON  turbo_: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x",
                                           (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS,
                                           (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET,
                                           (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                            gatts_set_OTA_attr_value(status_msg, len);
                        }
                        xSemaphoreGive(xSemaphoreWLC);
                    }
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}

/* ============================================================
 *  taskLost � opponent win (static instance, activated by RUN_LOST bit)
 * ============================================================ */
void taskLost(void *arg) {
    EventBits_t uxBits;
    (void)arg;

    for (;;) {
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU))
            uxBits = xEventGroupWaitBits(
             xEventGroupMpu,
             RUN_LOST,
             pdTRUE,
             pdFALSE,
             portMAX_DELAY);

        if ((uxBits & RUN_LOST) == 0) {       
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(2200));
            uxBits = xEventGroupGetBits(xEventGroupMpu);
            printf("lost 0:   T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x, callBackVibro=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & APAUSEON) == APAUSEON, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW, callBackVibro);
            if (ble_ota_config.control_ota == 4) {
                len = snprintf(status_msg, sizeof(status_msg), "Lost 0___________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                gatts_set_OTA_attr_value(status_msg, len);
            }
            if ((uxBits & (PLAYERWON | PLAYERLOST)) == 0) {
                xEventGroupSetBits(xEventGroupMpu, PLAYERLOST);
                printf("lost 1 :T_A=%x    T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_A) == T_A, (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & APAUSEON) == APAUSEON, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if (ble_ota_config.control_ota == 4) {
                    len = snprintf(status_msg, sizeof(status_msg), "lost 1___________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90, (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    gatts_set_OTA_attr_value(status_msg, len);
                }
                if (callBackVibro) {
                    xTimerStart(wake_down_disconn_timer, pdFALSE);
                    uint8_t signalMPU[1] = {2};
                    ble_api_set_char_value(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                    esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                    if (ret) {
                        ESP_LOGE("Error ", "set attr task Lost to value send +1 opponent error, error code = %x", ret);
                    }
                }


                printf("ENTER lost:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & APAUSEON) == APAUSEON, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if (ble_ota_config.control_ota == 4) {
                    len = snprintf(status_msg, sizeof(status_msg), "ENTER lost_______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    gatts_set_OTA_attr_value(status_msg, len);
                }
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    T90,
                    pdFALSE,
                    pdTRUE,
                    pdMS_TO_TICKS(portMAX_DELAY));
                printf("EXIT lost:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & APAUSEON) == APAUSEON, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                if (ble_ota_config.control_ota == 4) {
                    len = snprintf(status_msg, sizeof(status_msg), "EXIT lost______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST, (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    gatts_set_OTA_attr_value(status_msg, len);
                }
                xEventGroupSetBits(xEventGroupMpu, APAUSEON);
                xSemaphoreGive(xSemaphoreWLC);
            }
        
    }
}

/* ============================================================
 *  taskSetOverA � Set Over Algorithm A
 * ============================================================ */
void taskSetOverA(void* arg){
    EventBits_t uxBits;
    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU)) {
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                TSETINPROGRESS,
                pdFALSE,
                pdFALSE,
                portMAX_DELAY);
            if ((uxBits & TSETINPROGRESS) == TSETINPROGRESS){
                /* Wait for P_90 to appear, then require it to stay active for
                 * markEndGameTick ms without leaving the zone.
                 */
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    P_90,
                    pdFALSE,
                    pdTRUE,
                    portMAX_DELAY);
                int held_ms = 0;
                bool fired = false;
                while (!fired) {
                    vTaskDelay(pdMS_TO_TICKS(10));
                    uxBits = xEventGroupGetBits(xEventGroupMpu);
                    if ((uxBits & P_90) == P_90) {
                        held_ms += 10;
                        if (held_ms >= (int)markEndGameTick) {
                            fired = true;
                        }
                    } else {
                        held_ms = 0;
                    }
                }
                uxBits = xEventGroupGetBits(xEventGroupMpu);
                if ((uxBits & P_90) == P_90 && (uxBits & TSETINPROGRESS) == TSETINPROGRESS && (uxBits & T_90) == 0) {
                    printf("setoverA FIRE: held_ms=%d P_90=%x T_90=%x\n", held_ms,
                           (uxBits & P_90) == P_90, (uxBits & T_90) == T_90);
                    xEventGroupSetBits(xEventGroupMpu, T_A );
                    xEventGroupClearBits(xEventGroupMpu, T90 | TSETINPROGRESS | STARTSET | ASETOUT | APAUSEON);
                    uxBits=xEventGroupGetBits(xEventGroupMpu);
                    printf("setoverA        :T_A=%x T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                        ,(uxBits & T_A) == T_A, (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS
                        , (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST 
                        , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "setOverA________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    uint8_t signalMPU[1] = {1};
                    ble_api_set_char_value(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                    esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));

                    if (ret)  {
                        ESP_LOGE("Error ", "set attr SETOVER A to value set over error, error code = %x", ret);
                    }
                    if(xHandleDataStartSet){
                        vTaskResume(xHandleDataStartSet);
                    }
                    if(xHandleDataSetOut){
                        vTaskResume(xHandleDataSetOut);
                    }
                    /* taskLost is now a static instance activated by RUN_LOST bit */
                    xEventGroupSetBits(xEventGroupMpu, RUN_LOST);
                    if(!turbo){
                        accelUp(256);
                    }
                    printf("A0_P_C delay :T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                        ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                        ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                        ,(uxBits & A_MAX) == A_MAX ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "A0_P_C delay: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    xSemaphoreTake(xSemaphoreWLC, portMAX_DELAY);
                    printf("A1_P_C delay :T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                        ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                        ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                        ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "A1_P_C delay: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    if(xHandleDataStartSet){
                        vTaskSuspend(xHandleDataStartSet);
                    }
                    if(xHandleDataSetOut){
                        vTaskSuspend(xHandleDataSetOut);
                    }
                    xEventGroupClearBits(xEventGroupMpu, T_A | T_90 | T90 | PLAYERLOST |PLAYERWON | STARTSET  | TSETINPROGRESS );
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}

/* ============================================================
 *  taskSetOverB � Set Over Algorithm B
 * ============================================================ */
void taskSetOverB(void* arg){
    EventBits_t uxBits;
    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU) && imu_service_is_calibrated()) {
                /* Wait for P_90 to appear, then require it to stay active for
                 * markEndGameTick ms without leaving the zone.
                 */
                uxBits = xEventGroupWaitBits(
                    xEventGroupMpu,
                    P_90,
                    pdFALSE,
                    pdTRUE,
                    portMAX_DELAY);
                int held_ms = 0;
                bool fired = false;
                while (!fired) {
                    vTaskDelay(pdMS_TO_TICKS(10));
                    uxBits = xEventGroupGetBits(xEventGroupMpu);
                    if ((uxBits & P_90) == P_90) {
                        held_ms += 10;
                        if (held_ms >= (int)markEndGameTick) {
                            fired = true;
                        }
                    } else {
                        held_ms = 0;
                    }
                }
                uxBits = xEventGroupGetBits(xEventGroupMpu);
                if ((uxBits & P_90) == P_90 && (uxBits & T_A) == 0) {
                    printf("setoverB FIRE: held_ms=%d P_90=%x T_A=%x\n", held_ms,
                           (uxBits & P_90) == P_90, (uxBits & T_A) == T_A);
                    xEventGroupSetBits(xEventGroupMpu, T_90 );
                    xEventGroupClearBits(xEventGroupMpu, T90 | TSETINPROGRESS | STARTSET | ASETOUT | APAUSEON);
                    printf("setoverB        : T_A=%x T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n",(uxBits & T_A) == T_A, (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "setOverB_______: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    uint8_t signalMPU[1] = {1};
                    ble_api_set_char_value(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                    esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));

                    if (ret)  {
                        ESP_LOGE("Error ", "set attr Set Over B  to value set over error, error code = %x", ret);
                    }
                    if(xHandleDataStartSet)
                        vTaskResume(xHandleDataStartSet);
                    if(xHandleDataSetOut)
                        vTaskResume(xHandleDataSetOut);
                    /* taskLost is now a static instance activated by RUN_LOST bit */
                    xEventGroupSetBits(xEventGroupMpu, RUN_LOST);
                    if(!turbo){
                        accelUp(512);
                    }
                    printf("B0_P_C delay:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                        ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                        ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                        ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "B0_P_C delay: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    xSemaphoreTake(xSemaphoreWLC, portMAX_DELAY);
                    printf("B1_P_C delay  P_C:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                        ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                        ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                        ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                    if(ble_ota_config.control_ota==4){
                        len = snprintf(status_msg, sizeof(status_msg), "B1_P_C delay: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                        ble_api_ota_set_info(status_msg,len);
                    }
                    if(xHandleDataStartSet){
                        vTaskSuspend(xHandleDataStartSet);
                    }
                    if(xHandleDataSetOut){
                        vTaskSuspend(xHandleDataSetOut);
                    }
                    xEventGroupClearBits(xEventGroupMpu, T_A | T_90 | T90 | PLAYERLOST |PLAYERWON | STARTSET  | TSETINPROGRESS);
                }   
        }   
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}

/* ============================================================
 *  taskExitSet � exit from -90 position (T90)
 * ============================================================ */
void taskExitSet(void* arg){
    EventBits_t uxBits;
    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY 
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU)) {
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                P_90,
                pdFALSE,
                pdFALSE,
                pdMS_TO_TICKS(delayExitT90));
            if ((uxBits & P_90 ) == 0  ){
                xEventGroupSetBits(xEventGroupMpu, T90);
                win_lost=true;
                printf("EXIT-90:T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                    ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                    ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                    ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "EXIT-90 T90___: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                }    
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }            
}

/* ============================================================
 *  taskStartSet � detect start of rally
 * ============================================================ */
void taskStartSet(void* arg){
    EventBits_t uxBits;
    for(;;){
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY 
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU)) {
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                ANGLEOUTX | ANGLEOUTY | ANGLEOUTZ,
                pdTRUE,
                pdFALSE,
                pdMS_TO_TICKS(markStartGameTick));
            if ((uxBits & (ANGLEOUTX | ANGLEOUTY | ANGLEOUTZ  | P_90 | STARTSET)) == 0)
            {
                printf("START:  T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x \n"
                    ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & TSETINPROGRESS )==TSETINPROGRESS 
                    ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & STARTSET)==STARTSET 
                    ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "START___________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                } 
                uint8_t signalMPU[1] = {4};
                ble_api_set_char_value(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                                                 
                if (ret)
                {
                    ESP_LOGE("Error ", "set attr Start Set  to value start set error, error code = %x", ret);
                }
                xEventGroupSetBits(xEventGroupMpu, STARTSET);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}

/* ============================================================
 *  taskTlow � filter A_LOW on time
 * ============================================================ */
void taskTlow(void* arg){
    EventBits_t uxBits;
    for(;;){
        
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU)) {
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                A_LOW,
                pdFALSE,
                pdTRUE,
                pdMS_TO_TICKS(700));
            if ((uxBits & A_HIGH) == A_HIGH) {
                xEventGroupSetBits(xEventGroupMpu, TA_LOW);
                printf("TA_LOW!        :  T_90=%x T90=%x   P90=%x WIN=%x LOST=%x   P_C=%x A_MAX=%x OUT=%x LOW=%x \n"
                    ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & P90 )==P90 
                    ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & P_C)==P_C 
                    ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "TA_LOW!_________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                } 
            }
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
        //ESP_LOGI("MPU", "taskTlow deleted ");
        //vTaskDelete(NULL);
    }        
}

/* ============================================================
 *  taskSetIn � Set In Progress detection
 * ============================================================ */
void taskSetIn(void* arg){
    EventBits_t uxBits;
    for(;;){    
        uxBits = xEventGroupWaitBits(
            xEventGroup,
            EV_CONN | EV_MPU,
            pdFALSE,      // �� ���������� ����
            pdTRUE,       // ����� ��� ����
            portMAX_DELAY // ��� freqScan
        );
        if ((uxBits & (EV_CONN | EV_MPU)) == (EV_CONN | EV_MPU)) {
            uxBits = xEventGroupWaitBits(
                xEventGroupMpu,
                TA_LOW,
                pdTRUE,
                pdFALSE,
                pdMS_TO_TICKS(delayStartSet));
            if ((uxBits & T_90) == 0 && (uxBits & TA_LOW)==TA_LOW ) {
                xEventGroupSetBits(xEventGroupMpu, TSETINPROGRESS );   
                xEventGroupClearBits(xEventGroupMpu, ASETOUT );
                xEventGroupGetBits(xEventGroupMpu);
                printf("Set In         :  T_90=%x T90=%x   P90=%x WIN=%x LOST=%x   P_C=%x A_MAX=%x OUT=%x LOW=%x \n"
                    ,(uxBits & T_90)==T_90,(uxBits & T90)==T90, (uxBits & P90 )==P90 
                    ,(uxBits & PLAYERWON)==PLAYERWON,(uxBits & PLAYERLOST)==PLAYERLOST, (uxBits & P_C)==P_C 
                    ,(uxBits & APAUSEON )==APAUSEON ,(uxBits & ASETOUT )==ASETOUT ,(uxBits & TA_LOW)==TA_LOW );
                if(ble_ota_config.control_ota==4){
                    len = snprintf(status_msg, sizeof(status_msg), "Set In_________: T_90=%x T90=%x   PROGRESS=%x WIN=%x LOST=%x   START=%x A_MAX=%x OUT=%x LOW=%x", (uxBits & T_90) == T_90, (uxBits & T90) == T90,   (uxBits & TSETINPROGRESS) == TSETINPROGRESS, (uxBits & PLAYERWON) == PLAYERWON, (uxBits & PLAYERLOST) == PLAYERLOST , (uxBits & STARTSET) == STARTSET, (uxBits & A_MAX) == A_MAX, (uxBits & ASETOUT) == ASETOUT, (uxBits & TA_LOW) == TA_LOW);
                    ble_api_ota_set_info(status_msg,len);
                } 
                uint8_t signalMPU[1]={5};  
                ble_api_set_char_value(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                esp_err_t ret = ble_api_send_notification(BLE_CHAR_MPU, signalMPU, sizeof(signalMPU));
                if (ret){
                    ESP_LOGE("Error ", "set attr Set IN  to value set in progress  error, error code = %x", ret);
                } 
            } 
        }
        vTaskDelay(pdMS_TO_TICKS(freqScan));
    }
}
