#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>
#include <stdint.h>

// configurare pini hardware
#define F_CPU 16000000UL
#define TWI_FREQ 100000UL
#define TWI_PRESCALER 1

// adrese dispozitive i2c
#define LCD_ADDR 0x27
#define RTC_ADDR 0x68

// variabile pentru timp si stari
volatile uint32_t milisecunde = 0;
volatile uint8_t butonApasat = 0;
uint8_t alarmaActiva = 0;
int ultimulMinutAlarma = -1;
int pozitieServo = 0;

// initializare pwm pentru servo pe timer 1
void servo_init()
{
  DDRB |= (1 << PB1);
  TCCR1A = (1 << COM1A1) | (1 << WGM11);
  TCCR1B = (1 << WGM13) | (1 << WGM12) | (1 << CS11);
  ICR1 = 40000;
  OCR1A = 1088;
}

// setare unghi motor servo
void servo_scrie(int unghi)
{
  uint16_t puls = 1088 + ((uint32_t)unghi * (4800 - 1088)) / 180;
  OCR1A = puls;
  _delay_ms(600);
}

// initializare timer 2 la fiecare milisecunda
void timer2_init()
{
  TCCR2A = (1 << WGM21);
  TCCR2B = (1 << CS22);
  OCR2A = 249;
  TIMSK2 = (1 << OCIE2A);
}

// intrerupere pentru incrementare timp
ISR(TIMER2_COMPA_vect)
{
  milisecunde++;
}

// citire milisecunde in mod sigur
uint32_t uptime_ms()
{
  uint32_t ms;
  cli();
  ms = milisecunde;
  sei();
  return ms;
}

// functie de delay personalizata
void delay_ms(uint32_t ms)
{
  uint32_t start = uptime_ms();
  while ((uptime_ms() - start) < ms)
    ;
}

// configurare buton cu intrerupere externa
void buton_init()
{
  DDRD &= ~(1 << PD2);
  PORTD |= (1 << PD2);
  EICRA |= (1 << ISC01);
  EIMSK |= (1 << INT0);
}

// intrerupere la apasarea butonului
ISR(INT0_vect)
{
  butonApasat = 1;
}

// initializare modul i2c
void twi_init()
{
  TWSR = 0x00;
  TWBR = ((F_CPU / TWI_FREQ) - 16) / 2;
  TWCR = (1 << TWEN);
}

// trimitere semnal start pe bus
void twi_start()
{
  TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
  while (!(TWCR & (1 << TWINT)))
    ;
}

// trimitere semnal stop pe bus
void twi_stop()
{
  TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
  _delay_us(10);
}

// scriere octet pe i2c
void twi_write(uint8_t data)
{
  TWDR = data;
  TWCR = (1 << TWINT) | (1 << TWEN);
  while (!(TWCR & (1 << TWINT)))
    ;
}

// citire octet cu confirmare
uint8_t twi_read_ack()
{
  TWCR = (1 << TWINT) | (1 << TWEN) | (1 << TWEA);
  while (!(TWCR & (1 << TWINT)))
    ;
  return TWDR;
}

// citire octet fara confirmare
uint8_t twi_read_nack()
{
  TWCR = (1 << TWINT) | (1 << TWEN);
  while (!(TWCR & (1 << TWINT)))
    ;
  return TWDR;
}

// trimitere jumatate de octet catre lcd
void lcd_send_nibble(uint8_t nibble, uint8_t rs)
{
  uint8_t data = (nibble << 4) | 0x08;
  if (rs)
    data |= 0x01;

  twi_start();
  twi_write((LCD_ADDR << 1) | 0);
  twi_write(data | 0x04);
  twi_stop();
  _delay_us(1);

  twi_start();
  twi_write((LCD_ADDR << 1) | 0);
  twi_write(data & ~0x04);
  twi_stop();
  _delay_us(50);
}

// trimitere octet complet din doua bucati
void lcd_send_byte(uint8_t byte, uint8_t rs)
{
  lcd_send_nibble(byte >> 4, rs);
  lcd_send_nibble(byte & 0x0F, rs);
}

// trimitere comanda catre ecran
void lcd_cmd(uint8_t cmd)
{
  lcd_send_byte(cmd, 0);
  _delay_ms(2);
}

// afisare caracter pe ecran
void lcd_char(char c)
{
  lcd_send_byte(c, 1);
}

// afisare sir de caractere
void lcd_str(const char *s)
{
  while (*s)
    lcd_char(*s++);
}

// mutare cursor la coordonatele dorite
void lcd_set_cursor(uint8_t col, uint8_t row)
{
  uint8_t addr = col + (row == 0 ? 0x00 : 0x40);
  lcd_cmd(0x80 | addr);
}

// initializare ecran lcd in mod 4 biti
void lcd_init()
{
  _delay_ms(50);
  lcd_send_nibble(0x03, 0);
  _delay_ms(5);
  lcd_send_nibble(0x03, 0);
  _delay_ms(1);
  lcd_send_nibble(0x03, 0);
  _delay_ms(1);
  lcd_send_nibble(0x02, 0);
  _delay_ms(1);
  lcd_cmd(0x28);
  lcd_cmd(0x0C);
  lcd_cmd(0x06);
  lcd_cmd(0x01);
  _delay_ms(2);
}

// stergere continut ecran
void lcd_clear()
{
  lcd_cmd(0x01);
  _delay_ms(2);
}

// conversie din bcd in zecimal
uint8_t bcd2dec(uint8_t bcd)
{
  return (bcd >> 4) * 10 + (bcd & 0x0F);
}

// structura pentru datele de timp
typedef struct
{
  uint8_t sec, min, ora, zi_sapt, zi, luna, an;
} DateTime;

// citire timp curent din rtc
DateTime rtc_citeste()
{
  DateTime dt;
  twi_start();
  twi_write((RTC_ADDR << 1) | 0);
  twi_write(0x00);
  twi_stop();

  twi_start();
  twi_write((RTC_ADDR << 1) | 1);
  dt.sec = bcd2dec(twi_read_ack());
  dt.min = bcd2dec(twi_read_ack());
  dt.ora = bcd2dec(twi_read_ack());
  dt.zi_sapt = bcd2dec(twi_read_ack());
  dt.zi = bcd2dec(twi_read_ack());
  dt.luna = bcd2dec(twi_read_ack());
  dt.an = bcd2dec(twi_read_nack());
  twi_stop();
  return dt;
}

// denumiri zile saptamana pentru afisaj
const char *zile[] = {"Dum", "Lun", "Mar", "Mie", "Joi", "Vin", "Sam"};

// formatare cifre cu zero in fata
void afiseaza_doua_cifre(uint8_t val)
{
  char buf[3];
  buf[0] = '0' + val / 10;
  buf[1] = '0' + val % 10;
  buf[2] = '\0';
  lcd_str(buf);
}

// trimitere date ceas pe ecran
void afiseaza_lcd(DateTime dt)
{
  lcd_set_cursor(0, 0);
  uint8_t idx = dt.zi_sapt % 7;
  lcd_str(zile[idx]);
  lcd_char(' ');
  afiseaza_doua_cifre(dt.zi);
  lcd_char('/');
  afiseaza_doua_cifre(dt.luna);
  lcd_str("    ");

  lcd_set_cursor(0, 1);
  afiseaza_doua_cifre(dt.ora);
  lcd_char(':');
  afiseaza_doua_cifre(dt.min);
  lcd_char(':');
  afiseaza_doua_cifre(dt.sec);
  lcd_str("    ");
}

// programul principal
int main()
{
  // setare directie pini intrari si iesiri
  DDRB |= (1 << PB1);
  DDRD |= (1 << PD6);
  DDRD |= (1 << PD7);
  DDRD &= ~(1 << PD2);

  // oprire initiala buzzer si releu
  PORTD &= ~(1 << PD6);
  PORTD &= ~(1 << PD7);

  // apel functii initializare periferice
  twi_init();
  timer2_init();
  servo_init();
  buton_init();
  sei();

  // mesaj intampinare pe ecran
  lcd_init();
  lcd_set_cursor(0, 0);
  lcd_str("Sistem pornit");
  delay_ms(1500);
  lcd_clear();

  // aducere motor in pozitia de start
  servo_scrie(0);

  // bucla infinita a aplicatiei
  while (1)
  {
    DateTime now = rtc_citeste();

    if (!alarmaActiva)
    {
      afiseaza_lcd(now);
    }

    // verificare conditii declansare alarma noua
    if (now.sec == 0 &&
        now.min != ultimulMinutAlarma &&
        !alarmaActiva)
    {
      alarmaActiva = 1;
      ultimulMinutAlarma = now.min;
    }

    // actiuni in caz de alarma pornita
    if (alarmaActiva)
    {
      PORTD |= (1 << PD6);
      lcd_set_cursor(0, 0);
      lcd_str("! ALARMA !    ");
      lcd_set_cursor(0, 1);
      lcd_str("Luati pastila ");
    }

    // oprire alarma si rulare secventa dozator
    if (butonApasat && alarmaActiva)
    {
      butonApasat = 0;
      alarmaActiva = 0;

      PORTD &= ~(1 << PD6);

      // actionare motor servo
      pozitieServo += 50;
      if (pozitieServo > 150)
        pozitieServo = 0;
      servo_scrie(pozitieServo);

      // afisare mesaje pastila cazuta
      lcd_clear();
      lcd_set_cursor(0, 0);
      lcd_str("Se elibereaza.");
      lcd_set_cursor(0, 1);
      lcd_str("Pastila cazuta!");
      delay_ms(2000);

      // pornire pompa apa prin releu
      PORTD |= (1 << PD7);
      lcd_clear();
      lcd_set_cursor(0, 0);
      lcd_str("Se umple apa..");
      delay_ms(2000);
      PORTD &= ~(1 << PD7);

      // afisare finalizare ciclu doza
      lcd_clear();
      lcd_set_cursor(0, 0);
      lcd_str("Doza eliberata!");
      lcd_set_cursor(0, 1);
      lcd_str("Sanatate!      ");
      delay_ms(2000);

      lcd_clear();
    }
    else if (butonApasat)
    {
      butonApasat = 0;
    }

    delay_ms(200);
  }

  return 0;
}